#pragma once

#include <functional>
#include <string>

#include "auth_config.h"

namespace biopass {

// Whether `path` names a character device. Symlinks are followed, so a
// /dev/v4l/by-* link counts as its /dev/videoN.
bool isCharDevice(const std::string& path);

using CameraExists = std::function<bool(const std::string& path)>;

// A profile with no camera auto-selects and always matches. A profile's IR
// camera is its own, else the fallback unless allow_without_ir is set.
// The fallback IR camera is `anti_spoofing.ir_camera`, else the first
// ir_camera set in any profile. A device that merely exists (any USB device
// can claim a by-path port) never turns the IR check off unless the profile
// allows it. A missing IR device fails the IR check, so face fails closed.
CameraProfile pickCameraProfile(const FaceMethodConfig& face,
                                const CameraExists& exists = isCharDevice);

FaceMethodConfig withCameraProfile(FaceMethodConfig face, const CameraExists& exists = isCharDevice,
                                   CameraProfile* selected = nullptr);

}  // namespace biopass
