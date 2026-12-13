#pragma once

#include <atomic>
#include <string>

#include "auth_config.h"
#include "auth_method.h"
#include "image.h"
#include "session_engine.h"
#include "user_data.h"

namespace biopass {

class ICameraCaptureSession;
class FaceDetection;
class FaceAntiSpoofing;
struct Box;

// ai_model: the first check that needs it loads it (as the user), later attempts reuse
// it. A failed load fails the check.
// The model builds its own crop from the full frame (MiniFASv2 needs context around the
// face).
// ir_is_main_camera: the IR check then also requires monochrome frames.
bool checkAntiSpoof(const FaceMethodConfig& face_config, const std::string& username,
                    const ImageRGB& frame, const Box& face_box, const AuthConfig& config,
                    const UserData& data, SessionEngine<FaceAntiSpoofing>& ai_model,
                    FaceDetection* shared_detector,
                    ICameraCaptureSession* ir_camera_session = nullptr,
                    const std::atomic<bool>* cancel = nullptr, bool ir_is_main_camera = false);

}  // namespace biopass
