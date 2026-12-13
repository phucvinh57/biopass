# PAM Setup Guide

Biopass is meant as `auth sufficient`, an alternative to the password, not a second factor: when no method can run (e.g. no camera, fprintd not reachable) it returns `PAM_IGNORE` and the stack falls through to the next rule.

## Debian/Ubuntu

1. Verify the Biopass PAM profile exists:
    ```bash
    ls /usr/share/pam-configs/biopass
    ```
2. Enable the Biopass PAM profile.
    ```bash
    sudo pam-auth-update
    ```
3. Select `Biopass`. If you use fingerprint in Biopass, deselect `Fingerprint authentication`.
4. Test in a new terminal:
    ```bash
    sudo -k
    sudo true
    ```

## Fedora/RHEL

Fedora-based distros (Fedora, RHEL, CentOS, Rocky, Alma, ...) use `authselect`, not `pam-auth-update`. Follow your distro's `authselect` workflow and test in a new terminal before closing the current root session.

## Arch Linux

Arch uses neither `pam-auth-update` nor `authselect` by default; configure PAM manually. Keep a root terminal open while testing: incorrect PAM configuration can lock you out.

1. Verify the PAM module is installed:
    ```bash
    ls /usr/lib/security/libbiopass_pam.so
    ```
2. Edit the PAM service you want to protect, for example:
    ```bash
    sudoedit /etc/pam.d/system-auth
    ```
3. Add the `libbiopass_pam.so` line below `pam_systemd_home.so`, and raise `pam_systemd_home.so`'s `success=` count from 2 to 3. Arch's stock `auth` block becomes:
    ```pam
    auth       required                    pam_faillock.so      preauth
    -auth      [success=3 default=ignore]  pam_systemd_home.so
    auth       [success=2 default=ignore]  libbiopass_pam.so    authtok
    auth       [success=1 default=bad]     pam_unix.so          try_first_pass nullok
    auth       [default=die]               pam_faillock.so      authfail
    auth       optional                    pam_permit.so
    auth       required                    pam_env.so
    auth       required                    pam_faillock.so      authsucc
    ```
    `success=N` skips the next N rules, so every rule above an inserted line has to count it. Inserting the line without that (for example as `auth sufficient libbiopass_pam.so` above `pam_unix.so`) moves `pam_systemd_home.so`'s jump onto `pam_faillock.so authfail`, which ends the stack. Then `pam_setcred()` fails with `PERM_DENIED` for sessions that don't authenticate first, such as greetd's greeter and autologin, and the display manager doesn't start. A Biopass match skips `pam_unix.so` and the `authfail` rule, and the login screen's keyring lines (`pam_kwallet5.so`, `pam_gnome_keyring.so`, `pam_oo7.so`) still run, so `authtok` unlocks the keyring.
4. Test in a new terminal before closing the root terminal:
    ```bash
    sudo -k
    sudo true
    ```

## Module options

| Option | Effect |
| :--- | :--- |
| `quiet` | No status messages ("Looking for you...", ...). |
| `authtok` | After a face or fingerprint match on a login screen, set `PAM_AUTHTOK` to the password saved in the app, so the keyring unlocks. See [Keyring.md](Keyring.md). The Debian/Ubuntu profile sets it. |

Before adding `authtok` to a manual setup:

- Biopass must be an alternative to the password rules, not run before them. If a rule such as `pam_unix.so try_first_pass` ran after a Biopass success, it would take the saved password as a typed one, so a face match alone would pass a stack meant to need both.
- The keyring module's `auth` line (`pam_gnome_keyring.so`, `pam_kwallet5.so`, `pam_oo7.so`, ...) must still run after a Biopass success. The Debian/Ubuntu profile does this: `success=end` skips only the rest of `common-auth`, and the login screen's own keyring lines follow it. `sufficient` in an included file such as `system-auth` ends the whole stack at once, so the keyring lines after it never run.
- `pam_oo7.so` also reads `PAM_AUTHTOK` in its `session` line, so with oo7 the keyring can unlock even when its `auth` line was skipped. The `session` stack must list `session optional pam_oo7.so auto_start`.

To keep the saved keyring password in sync when the password changes, add a `password` rule after the one that changes it (`pam_unix.so`). The Debian/Ubuntu profile does this. On Arch, in `/etc/pam.d/system-auth`, after the `password ... pam_unix.so` line:

```pam
password optional libbiopass_pam.so
```

It always returns `PAM_IGNORE`, so it can't block a password change. It replaces the saved password only if the new one matches `/etc/shadow`. With a `required` `pam_unix.so` (Arch) it also runs after a failed change, finds no match, and prints that it could not update the saved password. Where `pam_unix.so` is `sufficient` (Fedora's `system-auth`), a rule after it never runs.

## Login screen and keyring

If Biopass is enabled for your login screen (GDM, SDDM, LightDM, ...), the login keyring (GNOME Keyring or oo7) / KWallet stays locked because no password is typed, unless you save your password in the app. See [Keyring.md](Keyring.md).

## Slow unlock on GNOME

GNOME's login and lock screens show each PAM message for at least 2 seconds (longer for long messages) and unlock only after the last one has been shown. Biopass sends one message when scanning starts ("Looking for you..." or "Touch the fingerprint sensor") and, at the login screen only, "Hello, <user>!" after a match. So an unlock takes about 2 seconds even when the face matches sooner.

To shorten it, scale GNOME's message times with `GDM_MESSAGE_TIME_MULTIPLIER` (any number above 0; default 1). For example, `0.25` turns 2 seconds into 0.5:

```bash
echo 'GDM_MESSAGE_TIME_MULTIPLIER=0.25' | sudo tee /etc/environment.d/90-gdm-messages.conf
```

GNOME Shell reads it when it starts, so log out and back in for the lock screen, and reboot for the login screen. To check that the lock screen sees it:

```bash
tr '\0' '\n' < /proc/$(pgrep -u "$USER" -x gnome-shell)/environ | grep GDM_MESSAGE_TIME_MULTIPLIER
```

Other ways to make it faster:

- The `quiet` module option drops Biopass's messages entirely.
- If GNOME's own fingerprint login is also on, it adds an "(or place finger on reader)" hint and claims the reader, so Biopass's fingerprint method can't use it (`Device was already claimed` in the Biopass log). Turn it off with `sudo -u gdm dbus-run-session gsettings set org.gnome.login-screen enable-fingerprint-authentication false` for the login screen, and `gsettings set org.gnome.login-screen enable-fingerprint-authentication false` for the lock screen.
