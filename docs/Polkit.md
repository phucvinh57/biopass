# Polkit Integration Guide

Desktop environments such as GNOME and KDE ask for your password or fingerprint in a dialog before changing protected settings.

![Interactive Auth](./images/interactive-auth.png)

This dialog is handled by [Polkit](https://github.com/polkit-org/polkit). Its strict device-access policy can stop Biopass from running there. To fix it:

1. Create a systemd override for `polkit-agent-helper`
    ```bash
    sudo systemctl edit 'polkit-agent-helper@.service'
    ```
2. Add this override, then save:
    ```ini
    [Service]
    # To allow camera use
    PrivateDevices=no
    DevicePolicy=auto
    DeviceAllow=char-video4linux rw
    DeviceAllow=char-media rw
    DeviceAllow=char-drm rw
    DeviceAllow=/dev/uinput rw

    # Only for Debug Mode: lets the helper write its log
    ReadWritePaths=-/var/log/biopass
    ```
3. Reload systemd and restart polkit
    ```bash
    sudo systemctl daemon-reload
    sudo systemctl restart polkit.service
    ```
4. In Biopass's UI, remove `pkexec` and `polkit-1` from the ignored services list. ![Ignore services](images/ignore-services.png)
5. Run `pkexec id`. If the override works, the camera opens and the polkit password window does not appear.


## What Biopass itself asks polkit for

The app changes root-owned data ([Data.md](Data.md)) through `pkexec`, with three actions (`/usr/share/polkit-1/actions/com.ticklab.biopass.policy`):

| Action | Tool | Asks for |
| --- | --- | --- |
| `com.ticklab.biopass.store` | `biopass-store`: your settings and faces | your own password, every time |
| `com.ticklab.biopass.models` | `biopass-models`: AI models shared by all users | an administrator's password |
| `com.ticklab.biopass.keyring` | `biopass-keyring`: saved login password | your own password, every time |

Keep `pkexec` and `polkit-1` in the ignored services list unless you need Biopass there: with them removed, a face match answers these prompts too, so whoever can show your face to the camera can change your Biopass settings.
