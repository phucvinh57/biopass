# IR Camera Guide

Biopass can use an infrared (IR) camera for face anti-spoofing, in addition to the AI anti-spoofing model. You pick it in the app as a video device. On save, the app stores a stable `/dev/v4l/by-id/...` or `/dev/v4l/by-path/...` link, because `/dev/videoN` numbers can change across boots and docking.

A raw `/dev/videoN` path in the config still works. The face settings list such paths with the device that now holds each number. Check them, click `Use stable paths` and save. They are never switched silently, because after docking a number may belong to another device.

## Requirements

- A Linux system where the IR sensor is exposed as a `/dev/video*` device.
- A working face setup in Biopass.
- Permission to access the camera device.

Biopass only reads from the configured IR video device. It does not manage the hardware IR emitter for your laptop or webcam.

## 1. Find the IR Camera Device

List video devices:

```bash
ls -l /dev/video*
```

`v4l2-ctl` makes devices easier to identify:

```bash
v4l2-ctl --list-devices
```

Look for the device node that belongs to your IR sensor, for example `/dev/video2`.

Biopass captures through libcamera, so `cam -l` (from `libcamera-tools`) or the `camera_capture_test --list-devices` / `--list-formats /dev/videoN` debug tool also work. That tool is not packaged: it is built from source with `make test-auth` (see [CONTRIBUTING.md](../CONTRIBUTING.md)).

A device that libcamera does not list (for example a custom DKMS driver or `v4l2loopback`) is opened directly through V4L2 when you select it by its `/dev/videoN` path. `camera_capture_test --list-formats /dev/videoN` works for it, but `--list-devices` does not show it.

## 2. Enable It In Biopass

In the app's face settings, under `Camera Profiles`:

1. Click `Add profile` if there is none yet, and choose the `Camera`.
2. Set the profile's `IR Camera` to the IR device.
3. Save your configuration.

The IR check does not need the AI model. To use the model as well, pick one under `Anti-Spoofing` → `AI Model`.

Every configured IR camera (separate, shared with the RGB camera, or used as the main camera) is checked for monochrome frames during both login and calibration so a colour webcam picked by mistake fails closed. That check only catches an RGB webcam picked by mistake — an RGB camera filming a greyscale scene can still pass it, so configure only a real IR node. If a real IR node is rejected during login, the debug log shows its `chroma` value. Please report it.

To use the IR sensor as the main camera too (enrol and sign in on IR), set the profile's `Camera` and `IR Camera` to the same IR node. The app then shows "IR camera is also the main camera: enrol and sign in with IR only."

### Shared RGB and IR webcams (Logitech BRIO `046d:085e`, Dell WB7022 `413c:c015`, etc.)

Linux exposes separate RGB and IR nodes, but libcamera can represent both as one RGB camera. Its listing can then show RGB formats even for the IR path. Check the nodes directly with V4L2 instead:

```bash
for device in /dev/v4l/by-id/*video-index*; do
  echo "=== $device ==="
  v4l2-ctl --device="$device" --list-formats
done
```

Keep the RGB node as the main camera and select the separate IR node offering native `GREY` (or planar 4:2:0 such as `NV12` on Windows Hello webcams) as `IR Camera` in the same camera profile. For example, on a Logitech BRIO `video-index0` offered `MJPG`/`YUYV` and `video-index2` offered `GREY`; on a Dell UltraSharp WB7022 `video-index0` offered `YUYV`/`MJPG`/`NV12` and `video-index2` offered `NV12`. Verify the formats instead of assuming these indices.

When both paths resolve to the same libcamera camera, Biopass captures RGB, releases that session, then opens the configured IR node directly through V4L2. This requires native `GREY` or planar 4:2:0 (`NV12`, `NV21`, or `YUV420`), including after driver negotiation, and rejects frames that are not monochrome (with the same greyscale-scene caveat as above). If opening, format negotiation, or the monochrome check fails, face authentication fails. It never substitutes the RGB stream. The debug log reports `Using direct V4L2 for IR node` and the negotiated format (`GREY`, `NV12`, `NV21`, or `YU12`). A passed IR check shows a face is visible in IR at roughly the same place and expected size as the colour face (centre within 20% of the frame; area within half to double the calibrated ratio by default, both measured relative to each camera's frame size). It does not show liveness or identity.

The app lists capture nodes using udev capabilities, hides metadata nodes and shows each node with its stable path, so RGB and IR can be told apart. Without udev capability data, it only lists index-0 nodes, so a secondary IR node may be missing. In that case, set its stable path in the relevant `camera_profiles[].ir_camera` field in `config.yaml` with the app closed.

### Calibrating different RGB and IR fields of view

When the selected profile has an IR camera, **Capture** also takes an IR image and measures the IR/RGB face-area ratio. Keep still and centred, with exactly one face visible in each camera. One pair is enough; new, unsaved captures from the same camera pair and image sizes are averaged in memory. Only the main camera's face crop is enrolled; the extra IR frame is not stored. No IR camera means the existing single-camera capture, without calibration.

**Save** stores only the image sizes and mean area ratio with the camera profile, not a sample count. Each new scan series replaces the previous calibration on Save; without new captures the saved calibration stays unchanged. Closing without saving discards the new captures. Older `samples` entries are ignored and disappear on the next Save. Changing either camera clears it. Login never learns or changes the calibration, and a calibration for different image sizes fails the IR check. After changing zoom or camera cropping, clear `ir_calibration` and capture again; image sizes alone cannot detect those changes.

The profile's optional `ir_area_ratio_tolerance` is a multiplicative area tolerance from `1.0` to `3.0`, default `2.0`. With an expected area ratio of `2.8` and tolerance `2.0`, measured ratios from `1.4` to `5.6` pass the size check. The centre-position check is unchanged. Larger tolerances accept larger discrepancies; a single pair is only an approximate calibration, not evidence of liveness.

These fields are preserved by the app but have no dedicated UI controls:

```yaml
camera_profiles:
  - camera: /dev/v4l/by-id/your-rgb-camera
    ir_camera: /dev/v4l/by-id/your-ir-camera
    ir_area_ratio_tolerance: 2.0
    ir_calibration:
      rgb_size: [1280, 720]
      ir_size: [340, 340]
      area_ratio: 2.8
```

Profiles without calibration keep the previous size comparison (expected ratio `1.0`). IR remains optional, but a requested IR capture that fails does not silently enrol an uncalibrated RGB face.

### Camera profiles (docked / undocked)

`Camera Profiles` are ordered camera + IR camera pairs. Face login needs at least one. If your cameras change (a dock camera, a closed lid), add one profile for each setup and order them with the arrow buttons.

At each authentication Biopass uses the first profile whose camera is connected.

- Every profile needs a `Camera` and an `IR Camera` choice: a device, or `None`.
- If no profile's camera is connected, Biopass auto-selects the first camera and checks with the first IR camera set in any profile.
- If the IR camera is missing, the IR check fails and face authentication fails (PAM falls through to the next method). Connecting a device never turns the IR check off.

`None` as the `IR Camera` asks "Use this profile without IR?" and, once confirmed, runs that profile with no IR check (`allow_without_ir` in `config.yaml`). Use it with care. A profile matches whenever a device appears at its camera path, so anyone with physical access who plugs a USB camera or gadget into that port (or a device with the same ID) skips the IR check.

A `config.yaml` written before profiles existed (`camera` and `anti_spoofing.ir_camera`) still works for login. The app turns those two settings into a profile when it opens the configuration, and writes the profile on the next save.

A hand-edited `config.yaml` can also hold profiles that the app does not offer:

- A profile with no `camera` auto-selects the first camera and always matches, so profiles below it are never used.
- A profile with no `ir_camera` and without `allow_without_ir` uses `anti_spoofing.ir_camera` if set, else the first IR camera set in any profile.

## 3. If The IR Emitter Stays Off On Linux

If the IR camera is detected but its emitter does not light up, use [`linux-enable-ir-emitter`](https://github.com/EmixamPP/linux-enable-ir-emitter):

```bash
VERSION=6.1.2
DIST=linux-enable-ir-emitter-$VERSION-release.systemd.x86-64.tar.gz
wget https://github.com/EmixamPP/linux-enable-ir-emitter/releases/download/$VERSION/$DIST
sudo tar -C / --no-same-owner -m -h -vxzf $DIST
```

Configure the emitter:

```bash
sudo linux-enable-ir-emitter configure
```

Once it works, enable it at boot:

```bash
sudo systemctl enable --now linux-enable-ir-emitter
```

## 4. If The IR Presence Check Fails Intermittently

Some IR emitters blink, so a single frame can be all-white or all-dark with no detectable face. Biopass retries the IR presence check (capture and detection) for up to `anti_spoofing.ir_presence_timeout_ms` in `config.yaml` (default `1500`). An IR face elsewhere in the frame, or of a very different size, does not count and is retried the same way. If failures persist, increase it; if your IR and colour cameras sit far apart or have very different fields of view, the position check can fail, which Debug Mode logs as the offset and area ratio. Values above `10000` are capped to `10000`, and `anti_spoofing.ir_warmup_delay_ms` is capped to `5000`. A whole Biopass login (all methods and retries) stops after 40 seconds, and the next PAM step (usually the password prompt) takes over.
