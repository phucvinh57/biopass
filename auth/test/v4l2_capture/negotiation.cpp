// Exercise the real V4L2 setup with a fake device that changes GREY to YUYV,
// and the capture loop with a fake device that streams scripted frames.
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "camera_capture.h"
#include "capture_policy.h"
#include "v4l2_capture.h"

extern "C" int __real_open(const char*, int, ...);
extern "C" int __real_close(int);
extern "C" int __real_fstat(int, struct stat*);
extern "C" int __real_ioctl(int, unsigned long, ...);
extern "C" void* __real_mmap(void*, size_t, int, int, int, off_t);
extern "C" int __real_munmap(void*, size_t);
extern "C" int __real_poll(struct pollfd*, nfds_t, int);

namespace {
constexpr const char* kDevice = "/dev/biopass-test-ir";
int g_path_fd = -1;
int g_capture_fd = -1;
uint32_t g_advertised = V4L2_PIX_FMT_GREY;
uint32_t g_negotiated = V4L2_PIX_FMT_GREY;
int g_formats_set = 0;
int g_buffer_requests = 0;
int g_failures = 0;

// One frame the fake camera hands out: every pixel has this luma.
struct ScriptedFrame {
  uint8_t luma = 0;
  bool error = false;
};

// When on, the fake goes past buffer allocation and streams `frames`, one per
// poll(); with none left, poll() times out.
struct Stream {
  bool on = false;
  std::deque<ScriptedFrame> frames;
  bool frame_ready = false;
  bool fail_requeue = false;
  int dequeued = 0;
  std::vector<void*> buffers;
};
Stream g_stream;
constexpr uint32_t kSide = 340;
constexpr uint32_t kFakeBuffers = 4;

size_t frameBytes() {
  return g_negotiated == V4L2_PIX_FMT_YUYV ? kSide * kSide * 2 : kSide * kSide;
}

void expect(bool ok, const char* what) {
  std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
  g_failures += !ok;
}
}  // namespace

extern "C" int __wrap_open(const char* path, int flags, ...) {
  if (std::strcmp(path, kDevice) == 0) {
    return g_path_fd = __real_open("/dev/null", O_RDONLY | O_CLOEXEC);
  }
  if (g_path_fd >= 0 && path == "/proc/self/fd/" + std::to_string(g_path_fd)) {
    return g_capture_fd = __real_open("/dev/null", O_RDONLY | O_CLOEXEC);
  }
  mode_t mode = 0;
  if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list args;
    va_start(args, flags);
    mode = va_arg(args, mode_t);
    va_end(args);
  }
  return __real_open(path, flags, mode);
}

extern "C" int __wrap_close(int fd) {
  if (fd == g_path_fd)
    g_path_fd = -1;
  if (fd == g_capture_fd)
    g_capture_fd = -1;
  return __real_close(fd);
}

extern "C" int __wrap_fstat(int fd, struct stat* info) {
  const int result = __real_fstat(fd, info);
  if (result == 0 && (fd == g_path_fd || fd == g_capture_fd)) {
    info->st_mode = S_IFCHR | 0600;
    info->st_rdev = makedev(81, 200);
  }
  return result;
}

extern "C" int __wrap_ioctl(int fd, unsigned long request, void* arg) {
  if (fd != g_capture_fd)
    return __real_ioctl(fd, request, arg);
  switch (request) {
    case VIDIOC_QUERYCAP:
      static_cast<v4l2_capability*>(arg)->capabilities =
          V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
      return 0;
    case VIDIOC_ENUM_FMT: {
      auto* format = static_cast<v4l2_fmtdesc*>(arg);
      if (format->index != 0)
        break;
      format->pixelformat = g_advertised;
      return 0;
    }
    case VIDIOC_ENUM_FRAMESIZES: {
      auto* size = static_cast<v4l2_frmsizeenum*>(arg);
      if (size->index != 0)
        break;
      size->type = V4L2_FRMSIZE_TYPE_DISCRETE;
      size->discrete.width = size->discrete.height = 340;
      return 0;
    }
    case VIDIOC_S_FMT: {
      auto* format = static_cast<v4l2_format*>(arg);
      expect(format->fmt.pix.pixelformat == g_advertised, "setup requests advertised format");
      ++g_formats_set;
      format->fmt.pix.pixelformat = g_negotiated;
      return 0;
    }
    case VIDIOC_REQBUFS:
      ++g_buffer_requests;
      if (g_stream.on) {
        auto* request = static_cast<v4l2_requestbuffers*>(arg);
        request->count = request->count == 0 ? 0 : kFakeBuffers;
        return 0;
      }
      // Stop the positive controls here: no actual buffers or hardware are needed.
      errno = ENOMEM;
      return -1;
  }
  if (g_stream.on) {
    switch (request) {
      case VIDIOC_QUERYBUF: {
        auto* buffer = static_cast<v4l2_buffer*>(arg);
        buffer->length = static_cast<uint32_t>(frameBytes());
        buffer->m.offset = buffer->index;
        return 0;
      }
      case VIDIOC_QBUF:
        if (g_stream.fail_requeue) {
          errno = EIO;
          return -1;
        }
        return 0;
      case VIDIOC_STREAMON:
      case VIDIOC_STREAMOFF:
        return 0;
      case VIDIOC_DQBUF: {
        if (!g_stream.frame_ready || g_stream.frames.empty()) {
          errno = EAGAIN;
          return -1;
        }
        const ScriptedFrame frame = g_stream.frames.front();
        g_stream.frames.pop_front();
        g_stream.frame_ready = false;
        auto* buffer = static_cast<v4l2_buffer*>(arg);
        buffer->index = static_cast<uint32_t>(g_stream.dequeued++ % kFakeBuffers);
        buffer->bytesused = static_cast<uint32_t>(frameBytes());
        buffer->flags = frame.error ? V4L2_BUF_FLAG_ERROR : 0;
        auto* pixels = static_cast<uint8_t*>(g_stream.buffers[buffer->index]);
        if (g_negotiated == V4L2_PIX_FMT_YUYV) {
          for (size_t i = 0; i < frameBytes(); i += 2) {
            pixels[i] = frame.luma;
            pixels[i + 1] = 128;
          }
        } else {
          std::memset(pixels, frame.luma, frameBytes());
        }
        return 0;
      }
    }
  }
  errno = EINVAL;
  return -1;
}

extern "C" void* __wrap_mmap(void* addr, size_t length, int prot, int flags, int fd, off_t offset) {
  if (fd < 0 || fd != g_capture_fd) {
    return __real_mmap(addr, length, prot, flags, fd, offset);
  }
  void* buffer = std::calloc(1, length);
  g_stream.buffers.push_back(buffer);
  return buffer;
}

extern "C" int __wrap_munmap(void* addr, size_t length) {
  for (void*& buffer : g_stream.buffers) {
    if (buffer == addr) {
      std::free(buffer);
      buffer = nullptr;
      return 0;
    }
  }
  return __real_munmap(addr, length);
}

extern "C" int __wrap_poll(struct pollfd* fds, nfds_t count, int timeout) {
  if (count != 1 || fds[0].fd < 0 || fds[0].fd != g_capture_fd) {
    return __real_poll(fds, count, timeout);
  }
  if (g_stream.frames.empty()) {
    fds[0].revents = 0;
    return 0;
  }
  g_stream.frame_ready = true;
  fds[0].revents = POLLIN;
  return 1;
}

namespace {

using biopass::CameraCaptureFormat;

std::unique_ptr<biopass::V4l2CaptureSession> openStream(uint32_t fourcc, CameraCaptureFormat format,
                                                        int warmup) {
  g_advertised = g_negotiated = fourcc;
  g_stream = Stream{};
  g_stream.on = true;
  return biopass::V4l2CaptureSession::open(kDevice, format, warmup, 100);
}

void script(std::initializer_list<ScriptedFrame> frames) {
  g_stream.frames.assign(frames);
  g_stream.dequeued = 0;
}

// The luma of the frame capture() returned, or -1 for none.
int captured(biopass::V4l2CaptureSession& session) {
  const ImageRGB image = session.capture();
  if (image.empty()) {
    return -1;
  }
  return static_cast<int>(biopass::meanLuma(image) + 0.5);
}

// YUYV goes through a limited-range conversion, so the luma comes back a few
// levels off. The scripted frames are far further apart than this.
bool near(int got, int want) { return got >= want - 12 && got <= want + 12; }

void testIrCapture() {
  const ScriptedFrame warm{1};
  const ScriptedFrame bad{99, true};

  auto session = openStream(V4L2_PIX_FMT_GREY, CameraCaptureFormat::V4L2Grey, 2);
  expect(session && session->isOpen(), "IR stream opens");
  if (!session) {
    return;
  }
  // Two warm-up frames, then four samples: the brightest that is not washed out.
  script({warm, warm, {40}, {120}, {250}, {80}, {130}});
  expect(captured(*session) == 120, "IR keeps the brightest frame that is not over-exposed");
  expect(g_stream.dequeued == 6, "IR reads its warm-up frames and four samples, no more");

  // Every capture warms up again, and a frame the driver flags is not a sample.
  script({warm, warm, bad, {30}, bad, {60}, {20}, {10}, {200}});
  expect(captured(*session) == 60, "IR drops flagged frames and still takes four samples");
  expect(g_stream.dequeued == 8, "IR warms up again on the next capture");

  script({warm, warm, {250}, {240}, {252}, {255}});
  expect(captured(*session) == 240, "only over-exposed frames: the least washed out");

  // The camera stops answering after one good sample: that frame is returned
  // and the session is closed.
  script({warm, warm, {70}});
  expect(captured(*session) == 70, "IR returns what it has when the camera stops");
  expect(!session->isOpen(), "a camera that stops answering closes the session");
  expect(captured(*session) == -1, "a closed session captures nothing");

  session = openStream(V4L2_PIX_FMT_GREY, CameraCaptureFormat::V4L2Grey, 2);
  script({warm});
  expect(session && captured(*session) == -1 && !session->isOpen(),
         "a camera that stops during warm-up gives nothing and closes");

  session = openStream(V4L2_PIX_FMT_GREY, CameraCaptureFormat::V4L2Grey, 0);
  script({bad, bad, bad});
  expect(session && captured(*session) == -1 && !session->isOpen(),
         "only flagged frames, then silence: nothing");

  session = openStream(V4L2_PIX_FMT_GREY, CameraCaptureFormat::V4L2Grey, 0);
  script({{50}, {60}, {70}, {80}});
  if (session) {
    g_stream.fail_requeue = true;
    expect(captured(*session) == -1 && !session->isOpen(),
           "a buffer that cannot be queued again ends the capture with nothing");
    g_stream.fail_requeue = false;
  }
}

void testColourCapture() {
  auto session = openStream(V4L2_PIX_FMT_YUYV, CameraCaptureFormat::Default, 3);
  expect(session && session->isOpen(), "colour stream opens");
  if (!session) {
    return;
  }
  script({{1}, {1}, {1}, {90}, {200}});
  expect(near(captured(*session), 90), "colour takes the first frame after the warm-up");
  expect(g_stream.dequeued == 4, "colour reads its warm-up frames and one sample");

  script({{150}, {30}});
  expect(near(captured(*session), 150), "colour warms up once: the next capture takes one frame");
  expect(g_stream.dequeued == 1, "colour reads a single frame on later captures");

  script({{99, true}, {99, true}, {110}});
  expect(near(captured(*session), 110), "colour skips flagged frames");
  session.reset();
  expect(g_path_fd == -1 && g_capture_fd == -1, "closing the stream closes both descriptors");
}

}  // namespace

int testNegotiation() {
  using biopass::CameraCaptureFormat;
  expect(!biopass::openCameraSession(std::nullopt, CameraCaptureFormat::DirectV4L2Grey),
         "direct IR requires an explicit node");
  g_advertised = V4L2_PIX_FMT_GREY;
  for (const auto format : {CameraCaptureFormat::DirectV4L2Grey, CameraCaptureFormat::V4L2Grey}) {
    for (const auto negotiated : {V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_YUYV}) {
      g_negotiated = negotiated;
      g_formats_set = g_buffer_requests = 0;
      const auto session = format == CameraCaptureFormat::DirectV4L2Grey
                               ? biopass::openCameraSession(kDevice, format, 0, 100)
                               : biopass::V4l2CaptureSession::open(kDevice, format, 0, 100);
      expect(!session, "fake device either rejects the format or stops at buffer allocation");
      expect(g_formats_set == 1, "setup reaches format negotiation");
      const bool reject = format == CameraCaptureFormat::DirectV4L2Grey &&
                          negotiated != V4L2_PIX_FMT_GREY && negotiated != V4L2_PIX_FMT_NV12;
      expect(g_buffer_requests == (reject ? 0 : 1),
             reject ? "direct IR rejects a driver-adjusted colour format before allocating buffers"
                    : "accepted formats reach buffer allocation (positive control)");
      expect(g_path_fd == -1 && g_capture_fd == -1, "failed setup closes both device descriptors");
    }
  }
  // NV12-only IR node (e.g. Dell WB7022): DirectV4L2Grey negotiates NV12 cleanly.
  g_advertised = V4L2_PIX_FMT_NV12;
  g_negotiated = V4L2_PIX_FMT_NV12;
  g_formats_set = g_buffer_requests = 0;
  const auto nv12_session =
      biopass::openCameraSession(kDevice, CameraCaptureFormat::DirectV4L2Grey, 0, 100);
  expect(!nv12_session && g_formats_set == 1 && g_buffer_requests == 1,
         "direct IR accepts an NV12-only IR node");
  expect(g_path_fd == -1 && g_capture_fd == -1, "NV12 setup closes both device descriptors");

  testIrCapture();
  testColourCapture();
  g_stream = Stream{};
  return g_failures;
}
