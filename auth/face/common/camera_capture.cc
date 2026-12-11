#include "camera_capture.h"

#include <dirent.h>
#include <libcamera/libcamera.h>
#include <spdlog/spdlog.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "camera_lifecycle.h"
#include "capture_policy.h"
#include "frame_sampling.h"
#include "pixel_convert.h"
#include "v4l2_capture.h"

namespace biopass {

namespace {

std::string device_label(const std::optional<std::string>& linux_video_device_path) {
  return linux_video_device_path.has_value() ? *linux_video_device_path : std::string("<default>");
}

// Routes libcamera's logging through spdlog (see setupBiopassLogger in helper.cc).
class SpdlogStreambuf : public std::streambuf {
 public:
  int overflow(int ch) override {
    if (ch == EOF) {
      return ch;
    }
    if (ch == '\n') {
      flushLine();
    } else {
      line_.push_back(static_cast<char>(ch));
    }
    return ch;
  }

 private:
  void flushLine() {
    if (!line_.empty()) {
      if (line_.find(" ERROR ") != std::string::npos ||
          line_.find(" FATAL ") != std::string::npos) {
        spdlog::error("libcamera: {}", line_);
      } else if (line_.find(" WARN ") != std::string::npos) {
        spdlog::warn("libcamera: {}", line_);
      } else {
        spdlog::info("libcamera: {}", line_);
      }
      line_.clear();
    }
  }

  std::string line_;
};

// Process-wide and outlives all sessions; RGB and IR capture run
// concurrently as two Cameras from this one manager.
std::shared_ptr<libcamera::CameraManager> cameraManager() {
  static std::mutex init_mutex;
  static std::shared_ptr<libcamera::CameraManager> manager;

  std::lock_guard<std::mutex> lock(init_mutex);
  if (manager) {
    return manager;
  }

  if (!std::getenv("LIBCAMERA_LOG_LEVELS") && !std::getenv("LIBCAMERA_LOG_FILE")) {
    static SpdlogStreambuf log_streambuf;
    static std::ostream log_stream(&log_streambuf);
    libcamera::logSetStream(&log_stream);
  }

  auto candidate = std::make_shared<libcamera::CameraManager>();
  if (candidate->start() != 0) {
    spdlog::error("FaceAuth: Failed to start libcamera CameraManager");
    return nullptr;
  }

  manager = std::move(candidate);
  return manager;
}

std::shared_ptr<libcamera::Camera> findCameraByPath(libcamera::CameraManager& manager,
                                                    const std::string& linux_video_device_path) {
  struct stat device_info{};
  if (stat(linux_video_device_path.c_str(), &device_info) != 0 || !S_ISCHR(device_info.st_mode)) {
    return nullptr;
  }

  for (const auto& camera : manager.cameras()) {
    const auto devices = camera->properties().get(libcamera::properties::SystemDevices);
    if (!devices) {
      continue;
    }
    for (const int64_t device : *devices) {
      if (device == static_cast<int64_t>(device_info.st_rdev)) {
        return camera;
      }
    }
  }
  return nullptr;
}

std::shared_ptr<libcamera::Camera> findCamera(
    libcamera::CameraManager& manager, const std::optional<std::string>& linux_video_device_path) {
  if (linux_video_device_path.has_value()) {
    // Not logged: openCameraSession falls back to direct V4L2.
    return findCameraByPath(manager, *linux_video_device_path);
  }

  const auto cameras = manager.cameras();
  if (cameras.empty()) {
    return nullptr;
  }
  return cameras.front();
}

// Maps the camera's SystemDevices dev_t entries back to /dev/video* paths
// (field debugging via listCameraDevices).
std::vector<std::string> videoPathsForCamera(const libcamera::Camera& camera) {
  std::vector<std::string> paths;
  const auto devices = camera.properties().get(libcamera::properties::SystemDevices);
  if (!devices) {
    return paths;
  }

  DIR* dir = opendir("/dev");
  if (!dir) {
    return paths;
  }
  struct dirent* entry;
  while ((entry = readdir(dir)) != nullptr) {
    const std::string name(entry->d_name);
    if (name.rfind("video", 0) != 0) {
      continue;
    }
    const std::string path = "/dev/" + name;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || !S_ISCHR(st.st_mode)) {
      continue;
    }
    for (const int64_t device : *devices) {
      if (device == static_cast<int64_t>(st.st_rdev)) {
        paths.push_back(path);
        break;
      }
    }
  }
  closedir(dir);
  std::sort(paths.begin(), paths.end());
  return paths;
}

// Packed RGB formats produced by libcamera's SoftISP (simple pipeline, e.g.
// IPU6 MIPI laptop cameras). See PackedRgbLayout for the byte order.
std::optional<PackedRgbLayout> packedRgbLayout(const libcamera::PixelFormat& format) {
  if (format == libcamera::formats::RGB888) {
    return PackedRgbLayout::kBgr24;
  }
  if (format == libcamera::formats::BGR888) {
    return PackedRgbLayout::kRgb24;
  }
  if (format == libcamera::formats::XRGB8888 || format == libcamera::formats::ARGB8888) {
    return PackedRgbLayout::kBgrx32;
  }
  if (format == libcamera::formats::XBGR8888 || format == libcamera::formats::ABGR8888) {
    return PackedRgbLayout::kRgbx32;
  }
  return std::nullopt;
}

bool isPlanarYuv(const libcamera::PixelFormat& format) {
  return format == libcamera::formats::NV12 || format == libcamera::formats::NV21 ||
         format == libcamera::formats::YUV420;
}

bool isSupportedPixelFormat(const libcamera::PixelFormat& format) {
  return format == libcamera::formats::YUYV || format == libcamera::formats::MJPEG ||
         format == libcamera::formats::R8 || isPlanarYuv(format) ||
         packedRgbLayout(format).has_value();
}

std::string listAvailableFormats(const libcamera::StreamFormats& formats) {
  std::ostringstream oss;
  bool first = true;
  for (const auto& format : formats.pixelformats()) {
    if (!first) {
      oss << ", ";
    }
    oss << format.toString();
    first = false;
  }
  return oss.str();
}

// Picks the most preferred format the camera offers, sets a capped size and
// validates the configuration.
bool negotiate(libcamera::CameraConfiguration& config, CameraCaptureFormat requested_format,
               const std::string& camera_label) {
  libcamera::StreamConfiguration& stream_config = config.at(0);
  const auto& formats = stream_config.formats();

  const auto available = formats.pixelformats();
  bool picked = false;
  for (const auto& candidate : pixelFormatPreference(requested_format)) {
    if (std::find(available.begin(), available.end(), candidate) != available.end()) {
      stream_config.pixelFormat = candidate;
      picked = true;
      break;
    }
  }

  if (!picked) {
    spdlog::error(
        "FaceAuth: Camera '{}' exposes none of the required pixel formats (available: {})",
        camera_label, listAvailableFormats(formats));
    return false;
  }

  const auto sizes = formats.sizes(stream_config.pixelFormat);
  const libcamera::Size full_size = formats.range(stream_config.pixelFormat).max;
  if (packedRgbLayout(stream_config.pixelFormat) && !full_size.isNull()) {
    // SoftISP crops (it does not scale) to the requested output size, so a
    // capped size would narrow the field of view. Take the full sensor frame.
    stream_config.size = full_size;
  } else if (const auto size = pickCaptureSize(sizes, stream_config.pixelFormat)) {
    stream_config.size = *size;
  } else {
    spdlog::warn("FaceAuth: Camera '{}' reports no discrete sizes for {}; using default {}",
                 camera_label, stream_config.pixelFormat.toString(), stream_config.size.toString());
  }
  const libcamera::PixelFormat requested_pixel_format = stream_config.pixelFormat;
  const libcamera::Size requested_size = stream_config.size;

  const auto validation = config.validate();
  if (validation == libcamera::CameraConfiguration::Invalid) {
    spdlog::error("FaceAuth: Invalid camera configuration for '{}'", camera_label);
    return false;
  }
  if (validation == libcamera::CameraConfiguration::Adjusted) {
    spdlog::warn("FaceAuth: Camera '{}' adjusted configuration from {}-{} to {}-{}", camera_label,
                 requested_size.toString(), requested_pixel_format.toString(),
                 stream_config.size.toString(), stream_config.pixelFormat.toString());
  }

  if (!isSupportedPixelFormat(stream_config.pixelFormat)) {
    spdlog::error(
        "FaceAuth: Camera '{}' adjusted configuration to unsupported format {} (available: {})",
        camera_label, stream_config.pixelFormat.toString(), listAvailableFormats(formats));
    return false;
  }

  if (requested_format == CameraCaptureFormat::V4L2Grey &&
      stream_config.pixelFormat != libcamera::formats::R8) {
    spdlog::warn("FaceAuth: Camera '{}' exposes no GREY format; falling back to decoded {} capture",
                 camera_label, stream_config.pixelFormat.toString());
  }

  spdlog::debug("FaceAuth: Camera '{}' configured as {}-{} (available: {})", camera_label,
                stream_config.size.toString(), stream_config.pixelFormat.toString(),
                listAvailableFormats(formats));
  return true;
}

// One plane of a mapped frame: its data and the bytes it holds.
struct PlaneView {
  const uint8_t* data = nullptr;
  size_t size = 0;
};

// Planes a 4:2:0 frame should have: NV12/NV21 two (Y, UV), YUV420 three (Y,
// U, V). A frame delivered as one plane is split at the plane sizes the
// stride implies; empty if it is too short.
std::vector<PlaneView> splitPlanarYuv(const libcamera::PixelFormat& pixel_format,
                                      const std::vector<PlaneView>& planes, int height,
                                      int stride) {
  const size_t want = pixel_format == libcamera::formats::YUV420 ? 3 : 2;
  if (planes.size() == want) {
    return planes;
  }
  if (planes.size() != 1 || height <= 0 || stride <= 0) {
    return {};
  }
  const size_t chroma_h = (static_cast<size_t>(height) + 1) / 2;
  const size_t y_size = static_cast<size_t>(stride) * static_cast<size_t>(height);
  // NV12's UV rows are as wide as Y's; YUV420's U and V rows are half.
  const size_t chroma_size = want == 2 ? static_cast<size_t>(stride) * chroma_h
                                       : static_cast<size_t>(stride / 2) * chroma_h;
  const PlaneView& whole = planes[0];
  if (whole.size < y_size + chroma_size * (want - 1)) {
    return {};
  }
  std::vector<PlaneView> split = {{whole.data, y_size}};
  for (size_t i = 1; i < want; ++i) {
    split.push_back({whole.data + y_size + chroma_size * (i - 1), chroma_size});
  }
  return split;
}

bool convertFrame(const libcamera::PixelFormat& pixel_format, const std::vector<PlaneView>& planes,
                  int width, int height, int stride, YuvMatrix yuv_matrix, ImageRGB& out) {
  if (planes.empty()) {
    return false;
  }
  if (isPlanarYuv(pixel_format)) {
    const auto yuv = splitPlanarYuv(pixel_format, planes, height, stride);
    if (yuv.size() == 2) {
      return nv12ToRgb(yuv[0].data, yuv[0].size, stride, yuv[1].data, yuv[1].size, stride, width,
                       height, pixel_format == libcamera::formats::NV21, out, yuv_matrix);
    }
    if (yuv.size() == 3) {
      return yuv420ToRgb(yuv[0].data, yuv[0].size, stride, yuv[1].data, yuv[1].size, yuv[2].data,
                         yuv[2].size, stride / 2, width, height, out, yuv_matrix);
    }
    return false;
  }
  const uint8_t* data = planes[0].data;
  const size_t bytes_used = planes[0].size;
  if (pixel_format == libcamera::formats::YUYV) {
    return yuyvToRgb(data, bytes_used, width, height, stride, out, yuv_matrix);
  }
  if (pixel_format == libcamera::formats::R8) {
    return greyToRgb(data, bytes_used, width, height, stride, out);
  }
  if (pixel_format == libcamera::formats::MJPEG) {
    return mjpegToRgb(data, bytes_used, out);
  }
  if (const auto layout = packedRgbLayout(pixel_format)) {
    return packedRgbToRgb(data, bytes_used, width, height, stride, *layout, out);
  }
  return false;
}

class LibcameraCaptureSession : public ICameraCaptureSession {
 public:
  static std::unique_ptr<LibcameraCaptureSession> open(
      std::shared_ptr<libcamera::CameraManager> manager, std::shared_ptr<libcamera::Camera> camera,
      CameraCaptureFormat requested_format, std::string camera_label, int warmup_frames,
      int capture_timeout_ms) {
    auto session = std::unique_ptr<LibcameraCaptureSession>(
        new LibcameraCaptureSession(std::move(manager), std::move(camera), requested_format,
                                    std::move(camera_label), warmup_frames, capture_timeout_ms));
    if (!session->setup()) {
      return nullptr;
    }
    return session;
  }

  ~LibcameraCaptureSession() override { close(); }

  bool isOpen() const override { return lifecycle_.isStarted() && !events_->disconnected; }

  ImageRGB capture() override {
    if (!isOpen()) {
      return {};
    }

    const bool has_timeout = capture_timeout_ms_ > 0;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(std::max(0, capture_timeout_ms_));

    // A long-idle session must never return a stale frame.
    if (!drainPending()) {
      close();
      return {};
    }

    // Colour sessions warm up once; grey/IR sessions warm up on every capture
    // to let the IR emitter and auto-exposure settle.
    const int discard_count = (is_grey_ || !warmed_up_) ? warmup_frames_ : 0;
    warmed_up_ = true;
    for (int i = 0; i < discard_count; ++i) {
      libcamera::Request* request = waitForRequest(deadline, has_timeout);
      if (!request) {
        return {};
      }
      if (!requeue(request)) {
        close();
        return {};
      }
    }

    // Many IR emitters strobe lit/dark, and a fixed warmup count lands on the
    // same phase every time, so sample several frames and keep the brightest
    // one that isn't over-exposed.
    const int samples = is_grey_ ? kIrCaptureSampleFrames : 1;
    FrameSampling sampling(samples, kMaxDroppedFrames);
    ImageRGB best;
    double best_mean = 0.0;
    while (sampling.wantsMore()) {
      libcamera::Request* request = waitForRequest(deadline, has_timeout);
      if (!request) {
        break;
      }
      ImageRGB image;
      const bool ok = frameSucceeded(request) && extractFrame(request, image);
      if (!requeue(request)) {
        close();
        return {};
      }
      if (!ok) {
        sampling.recordDropped();
        continue;
      }
      sampling.recordGood();
      const double mean = samples > 1 ? meanLuma(image) : 0.0;
      if (best.empty() || irFrameScore(mean) > irFrameScore(best_mean)) {
        best_mean = mean;
        best = std::move(image);
      }
    }
    if (!sampling.gotAny() && isOpen()) {
      spdlog::error("FaceAuth: No usable frame from '{}' after {} dropped frames", camera_label_,
                    kMaxDroppedFrames);
    }
    if (samples > 1 && !best.empty()) {
      spdlog::debug("FaceAuth: Kept brightest of {} frames from '{}' (mean={:.1f})", samples,
                    camera_label_, best_mean);
    }
    return best;
  }

 private:
  LibcameraCaptureSession(std::shared_ptr<libcamera::CameraManager> manager,
                          std::shared_ptr<libcamera::Camera> camera,
                          CameraCaptureFormat requested_format, std::string camera_label,
                          int warmup_frames, int capture_timeout_ms)
      : manager_(std::move(manager)),
        camera_(std::move(camera)),
        camera_label_(std::move(camera_label)),
        is_grey_(requested_format == CameraCaptureFormat::V4L2Grey),
        warmup_frames_(std::max(0, warmup_frames)),
        capture_timeout_ms_(capture_timeout_ms) {}

  bool setup() {
    config_ = camera_->generateConfiguration({libcamera::StreamRole::StillCapture});
    if (!config_ || config_->size() == 0) {
      spdlog::error("FaceAuth: Failed to generate camera configuration for '{}'", camera_label_);
      return false;
    }

    if (!negotiate(*config_,
                   is_grey_ ? CameraCaptureFormat::V4L2Grey : CameraCaptureFormat::Default,
                   camera_label_)) {
      return false;
    }

    if (camera_->acquire() != 0) {
      spdlog::error("FaceAuth: Failed to acquire camera '{}'", camera_label_);
      return false;
    }
    lifecycle_.markAcquired();

    if (camera_->configure(config_.get()) != 0) {
      spdlog::error("FaceAuth: Failed to configure camera '{}'", camera_label_);
      return false;
    }

    libcamera::StreamConfiguration& stream_config = config_->at(0);
    pixel_format_ = stream_config.pixelFormat;
    width_ = static_cast<int>(stream_config.size.width);
    height_ = static_cast<int>(stream_config.size.height);
    stride_ = static_cast<int>(stream_config.stride);
    yuv_matrix_ = (stream_config.colorSpace && stream_config.colorSpace->ycbcrEncoding ==
                                                   libcamera::ColorSpace::YcbcrEncoding::Rec709)
                      ? YuvMatrix::kBt709
                      : YuvMatrix::kBt601;
    stream_ = stream_config.stream();

    allocator_ = std::make_unique<libcamera::FrameBufferAllocator>(camera_);
    if (allocator_->allocate(stream_) < 0) {
      spdlog::error("FaceAuth: Failed to allocate buffers for '{}'", camera_label_);
      return false;
    }

    for (const auto& buffer : allocator_->buffers(stream_)) {
      auto request = camera_->createRequest();
      if (!request || request->addBuffer(stream_, buffer.get()) < 0) {
        spdlog::error("FaceAuth: Failed to create capture request for '{}'", camera_label_);
        return false;
      }
      if (!mapBuffer(buffer.get())) {
        spdlog::error("FaceAuth: Failed to mmap buffer for '{}'", camera_label_);
        return false;
      }
      requests_.push_back(std::move(request));
    }

    // The callbacks hold `events`, never `this`: after an unplug one may still
    // run once the session is gone (see close()).
    auto events = events_;
    camera_->requestCompleted.connect(events.get(), [events](libcamera::Request* request) {
      if (request->status() == libcamera::Request::RequestCancelled) {
        return;
      }
      {
        std::lock_guard<std::mutex> lock(events->mutex);
        events->completed.push_back(request);
      }
      events->ready.notify_one();
    });
    // Never disconnected: an unplug is signalled from another thread at any
    // time, libcamera calls slots without holding its lock, and disconnect()
    // deletes the slot at once. Each session leaves this small slot behind.
    camera_->disconnected.connect(events.get(), [events]() {
      {
        std::lock_guard<std::mutex> lock(events->mutex);
        events->disconnected = true;
      }
      events->ready.notify_all();
    });

    if (camera_->start() < 0) {
      spdlog::error("FaceAuth: Failed to start camera '{}'", camera_label_);
      camera_->requestCompleted.disconnect(events_.get());
      return false;
    }
    lifecycle_.markStarted();

    for (auto& request : requests_) {
      if (camera_->queueRequest(request.get()) < 0) {
        // The camera owns the requests already queued. close() (via the
        // destructor) stops it; the failure may be an unplug, where stop()
        // cancels nothing, so the buffers are kept.
        spdlog::error("FaceAuth: Failed to queue initial request for '{}'", camera_label_);
        lifecycle_.markRequestsHeld();
        return false;
      }
    }

    return true;
  }

  // Maps every plane: one mmap per distinct fd (planes often share one),
  // covering the furthest plane end on it.
  bool mapBuffer(libcamera::FrameBuffer* buffer) {
    const auto& planes = buffer->planes();
    if (planes.empty()) {
      return false;
    }
    std::map<int, size_t> fd_sizes;
    for (const auto& plane : planes) {
      if (plane.length > SIZE_MAX - plane.offset) {
        return false;
      }
      size_t& size = fd_sizes[plane.fd.get()];
      size = std::max(size, static_cast<size_t>(plane.offset) + plane.length);
    }

    Mapping mapping;
    std::map<int, const uint8_t*> fd_bases;
    for (const auto& [fd, size] : fd_sizes) {
      void* base = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
      if (base == MAP_FAILED) {
        unmap(mapping);
        return false;
      }
      mapping.regions.emplace_back(base, size);
      fd_bases[fd] = static_cast<const uint8_t*>(base);
    }
    for (const auto& plane : planes) {
      mapping.planes.push_back({fd_bases[plane.fd.get()] + plane.offset, plane.length});
    }
    mappings_[buffer] = std::move(mapping);
    return true;
  }

  libcamera::Request* waitForRequest(std::chrono::steady_clock::time_point deadline,
                                     bool has_timeout) {
    std::unique_lock<std::mutex> lock(events_->mutex);
    const auto ready = [this] { return !events_->completed.empty() || events_->disconnected; };
    bool have_request;
    if (has_timeout) {
      have_request = events_->ready.wait_until(lock, deadline, ready);
    } else {
      events_->ready.wait(lock, ready);
      have_request = true;
    }
    if (have_request && events_->completed.empty()) {
      spdlog::error("FaceAuth: Camera '{}' was disconnected", camera_label_);
      lock.unlock();
      close();
      return nullptr;
    }
    if (!have_request) {
      spdlog::error("FaceAuth: Timed out waiting for frame from '{}'", camera_label_);
      lock.unlock();
      close();
      return nullptr;
    }
    libcamera::Request* request = events_->completed.front();
    events_->completed.pop_front();
    return request;
  }

  // Requeues every completed request. False if one couldn't be requeued; the
  // caller must then close() (outside the lock).
  bool drainPending() {
    std::lock_guard<std::mutex> lock(events_->mutex);
    while (!events_->completed.empty()) {
      libcamera::Request* request = events_->completed.front();
      events_->completed.pop_front();
      if (!requeue(request)) {
        return false;
      }
    }
    return true;
  }

  // A request that can't be requeued is lost, so the session would slowly run
  // out of requests and time out. Callers treat this as a capture failure.
  bool requeue(libcamera::Request* request) {
    request->reuse(libcamera::Request::ReuseBuffers);
    const int ret = camera_->queueRequest(request);
    if (ret < 0) {
      // May be an unplug whose disconnected signal hasn't fired yet.
      spdlog::error("FaceAuth: Failed to requeue request for '{}': {}", camera_label_, ret);
      lifecycle_.markRequestsHeld();
      return false;
    }
    return true;
  }

  // An errored or cancelled buffer holds partial or stale data.
  bool frameSucceeded(libcamera::Request* request) {
    libcamera::FrameBuffer* buffer = request->findBuffer(stream_);
    if (buffer && buffer->metadata().status == libcamera::FrameMetadata::FrameSuccess) {
      return true;
    }
    spdlog::debug("FaceAuth: Dropping frame with status {} from '{}'",
                  buffer ? static_cast<int>(buffer->metadata().status) : -1, camera_label_);
    return false;
  }

  // Call only after frameSucceeded(), which checks the buffer exists.
  bool extractFrame(libcamera::Request* request, ImageRGB& out) {
    libcamera::FrameBuffer* buffer = request->findBuffer(stream_);
    const auto it = mappings_.find(buffer);
    const auto metadata = buffer->metadata().planes();
    if (it == mappings_.end() || metadata.empty() || metadata.size() != it->second.planes.size()) {
      spdlog::error("FaceAuth: Frame from '{}' has no mapped data", camera_label_);
      return false;
    }
    // Never read past a plane's mapping, whatever the driver reports as used.
    std::vector<PlaneView> planes;
    for (size_t i = 0; i < metadata.size(); ++i) {
      const PlaneView& mapped = it->second.planes[i];
      planes.push_back({mapped.data, std::min<size_t>(metadata[i].bytesused, mapped.size)});
    }
    if (!convertFrame(pixel_format_, planes, width_, height_, stride_, yuv_matrix_, out)) {
      spdlog::error("FaceAuth: Failed to convert frame from '{}'", camera_label_);
      return false;
    }
    // Only MJPEG can differ: it decodes at its own header size.
    if ((out.width != width_ || out.height != height_) && !warned_frame_size_) {
      warned_frame_size_ = true;
      spdlog::warn("FaceAuth: Camera '{}' sends {}x{} frames, configured {}x{}", camera_label_,
                   out.width, out.height, width_, height_);
    }
    return true;
  }

  // After a real stop() every request has completed or been cancelled.
  bool anyRequestPending() const {
    return std::any_of(requests_.begin(), requests_.end(), [](const auto& request) {
      return request->status() == libcamera::Request::RequestPending;
    });
  }

  // Safe to call more than once.
  void close() {
    // After an unplug stop() is a no-op that leaves requests in the pipeline.
    if (events_->disconnected) {
      lifecycle_.markDisconnected();
    }
    if (lifecycle_.needsStop()) {
      const int ret = camera_->stop();
      if (ret < 0) {
        spdlog::error("FaceAuth: Failed to stop camera '{}': {}", camera_label_, ret);
      }
      // libcamera marks an unplugged camera stopped before it signals, so
      // stop() may have cancelled nothing; a request still pending is held.
      if (events_->disconnected || anyRequestPending()) {
        lifecycle_.markRequestsHeld();
      }
      lifecycle_.markStopped(ret == 0);
    }
    {
      std::lock_guard<std::mutex> lock(events_->mutex);
      events_->completed.clear();
    }
    for (auto& [buffer, mapping] : mappings_) {
      unmap(mapping);
    }
    mappings_.clear();
    if (lifecycle_.canFreeBuffers()) {
      // stop() was a barrier, so requestCompleted isn't running.
      camera_->requestCompleted.disconnect(events_.get());
      requests_.clear();
      allocator_.reset();
    } else {
      // libcamera may still hold these, and may still complete them, so the
      // requestCompleted slot stays connected. Leaking beats a use-after-free;
      // the leaked allocator keeps the Camera, and with it the slot, alive.
      for (auto& request : requests_) {
        (void)request.release();
      }
      requests_.clear();
      (void)allocator_.release();
    }
    if (lifecycle_.needsRelease()) {
      camera_->release();
      lifecycle_.markReleased();
    }
  }

  // A buffer's mmapped regions (address, size) and its planes within them.
  struct Mapping {
    std::vector<std::pair<void*, size_t>> regions;
    std::vector<PlaneView> planes;
  };

  static void unmap(Mapping& mapping) {
    for (const auto& [base, size] : mapping.regions) {
      munmap(base, size);
    }
    mapping.regions.clear();
    mapping.planes.clear();
  }

  std::shared_ptr<libcamera::CameraManager> manager_;
  std::shared_ptr<libcamera::Camera> camera_;
  std::string camera_label_;
  bool is_grey_ = false;
  int warmup_frames_ = 0;
  int capture_timeout_ms_ = 0;
  bool warmed_up_ = false;

  std::unique_ptr<libcamera::CameraConfiguration> config_;
  libcamera::Stream* stream_ = nullptr;
  libcamera::PixelFormat pixel_format_;
  int width_ = 0;
  int height_ = 0;
  bool warned_frame_size_ = false;
  int stride_ = 0;
  YuvMatrix yuv_matrix_ = YuvMatrix::kBt601;

  std::unique_ptr<libcamera::FrameBufferAllocator> allocator_;
  std::vector<std::unique_ptr<libcamera::Request>> requests_;
  std::map<libcamera::FrameBuffer*, Mapping> mappings_;

  // Shared with the libcamera callbacks, which may outlive the session.
  struct Events {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<libcamera::Request*> completed;
    // Set from libcamera's thread when the camera is unplugged.
    std::atomic<bool> disconnected{false};
  };
  std::shared_ptr<Events> events_ = std::make_shared<Events>();

  CameraLifecycle lifecycle_;
};

}  // namespace

bool shareLibcameraCamera(const std::optional<std::string>& main_path, const std::string& ir_path) {
  auto manager = cameraManager();
  if (!manager) {
    return false;
  }
  auto ir_camera = findCameraByPath(*manager, ir_path);
  return ir_camera && ir_camera == findCamera(*manager, main_path);
}

std::unique_ptr<ICameraCaptureSession> openCameraSession(
    const std::optional<std::string>& linux_video_device_path, CameraCaptureFormat format,
    int warmup_frames, int capture_timeout_ms) {
  if (format == CameraCaptureFormat::DirectV4L2Grey) {
    if (!linux_video_device_path) {
      return nullptr;
    }
    spdlog::debug("FaceAuth: Using direct V4L2 for IR node '{}'", *linux_video_device_path);
    return V4l2CaptureSession::open(*linux_video_device_path, format, warmup_frames,
                                    capture_timeout_ms);
  }

  auto manager = cameraManager();
  auto camera = manager ? findCamera(*manager, linux_video_device_path) : nullptr;
  if (!camera && linux_video_device_path.has_value()) {
    // Platform ISP drivers (e.g. apple-isp), custom DKMS drivers, and
    // v4l2loopback are invisible to libcamera (or libcamera may fail to start
    // in restricted PAM sandboxes like polkit-agent-helper).
    spdlog::info("FaceAuth: Camera path '{}' is not a libcamera device; trying direct V4L2",
                 *linux_video_device_path);
    return V4l2CaptureSession::open(*linux_video_device_path, format, warmup_frames,
                                    capture_timeout_ms);
  }
  if (!camera) {
    for (const auto& device : listV4l2CaptureDevices()) {
      auto session =
          V4l2CaptureSession::open(device.path, format, warmup_frames, capture_timeout_ms);
      if (session) {
        spdlog::info("FaceAuth: No libcamera devices; auto-selected V4L2 camera '{}' ({})",
                     device.path, device.card);
        return session;
      }
    }
    spdlog::error("FaceAuth: No usable camera devices reported by libcamera or V4L2");
    return nullptr;
  }

  return LibcameraCaptureSession::open(manager, camera, format,
                                       device_label(linux_video_device_path), warmup_frames,
                                       capture_timeout_ms);
}

ImageRGB captureImageByIRCamera(const std::string& device_path, int warmup_frames,
                                int capture_timeout_ms) {
  if (device_path.empty()) {
    spdlog::error("FaceAuth: IR camera capture requires a /dev/video* path");
    return {};
  }

  auto session = openCameraSession(device_path, CameraCaptureFormat::V4L2Grey, warmup_frames,
                                   capture_timeout_ms);
  if (!session) {
    return {};
  }

  return session->capture();
}

std::vector<CameraDeviceInfo> listCameraDevices() {
  std::vector<CameraDeviceInfo> result;
  std::set<int64_t> libcamera_rdevs;
  auto manager = cameraManager();
  if (manager) {
    for (const auto& camera : manager->cameras()) {
      CameraDeviceInfo info;
      info.id = camera->id();
      const auto model = camera->properties().get(libcamera::properties::Model);
      info.model = model ? std::string(*model) : info.id;
      info.video_paths = videoPathsForCamera(*camera);
      if (const auto devices = camera->properties().get(libcamera::properties::SystemDevices)) {
        for (const int64_t device : *devices) {
          libcamera_rdevs.insert(device);
        }
      }
      result.push_back(std::move(info));
    }
  }

  for (const auto& device : listV4l2CaptureDevices()) {
    if (libcamera_rdevs.count(static_cast<int64_t>(device.rdev)) > 0) {
      continue;
    }
    CameraDeviceInfo info;
    info.id = "v4l2:" + device.path;
    info.model = device.card.empty() ? device.path : device.card;
    info.video_paths = {device.path};
    result.push_back(std::move(info));
  }
  return result;
}

std::vector<CameraFormatDesc> listCameraFormats(const std::string& device_path) {
  std::vector<CameraFormatDesc> result;
  auto manager = cameraManager();
  auto camera = manager ? findCameraByPath(*manager, device_path) : nullptr;
  if (!camera) {
    return listV4l2Formats(device_path);
  }

  auto config = camera->generateConfiguration({libcamera::StreamRole::StillCapture});
  if (!config || config->size() == 0) {
    return result;
  }

  const auto& formats = config->at(0).formats();
  for (const auto& pixel_format : formats.pixelformats()) {
    CameraFormatDesc desc;
    desc.pixel_format = pixel_format.toString();
    desc.supported = isSupportedPixelFormat(pixel_format);
    for (const auto& size : formats.sizes(pixel_format)) {
      desc.sizes.emplace_back(static_cast<int>(size.width), static_cast<int>(size.height));
    }
    result.push_back(std::move(desc));
  }
  return result;
}

}  // namespace biopass
