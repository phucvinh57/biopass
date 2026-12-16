# PAM Setup Guide

Biopass is an alternative to the password (`auth sufficient`), not a second factor. When no method can run (no camera, fprintd unreachable), it returns `PAM_IGNORE` and the stack falls through to the next rule.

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

Arch uses neither `pam-auth-update` nor `authselect`, so configure PAM manually. Keep a root terminal open while testing. A wrong PAM configuration can lock you out.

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
    `success=N` skips the next N rules, so every rule above an inserted line has to count it. Without that (for example `auth sufficient libbiopass_pam.so` above `pam_unix.so`), `pam_systemd_home.so`'s jump lands on `pam_faillock.so authfail`, which ends the stack. Then `pam_setcred()` fails with `PERM_DENIED` for sessions that don't authenticate first, such as greetd's greeter and autologin, and the display manager doesn't start. A Biopass match skips `pam_unix.so` and the `authfail` rule, and the login screen's keyring lines (`pam_kwallet5.so`, `pam_gnome_keyring.so`, `pam_oo7.so`) still run, so `authtok` unlocks the keyring.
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
- `pam_oo7.so` also reads `PAM_AUTHTOK` in its `session` line, so with oo7 the keyring can unlock even if its `auth` line was skipped. The `session` stack must list `session optional pam_oo7.so auto_start`.

To keep the saved keyring password in sync when the password changes, add a `password` rule after the one that changes it (`pam_unix.so`). The Debian/Ubuntu profile does this. On Arch, in `/etc/pam.d/system-auth`, after the `password ... pam_unix.so` line:

```pam
password optional libbiopass_pam.so
```

It always returns `PAM_IGNORE`, so it can't block a password change. It replaces the saved password only if the new one matches `/etc/shadow`. With a `required` `pam_unix.so` (Arch) it also runs after a failed change, finds no match and prints that it could not update the saved password. Where `pam_unix.so` is `sufficient` (Fedora's `system-auth`), a rule after it never runs.

## Remote sessions

Face login is skipped (the module returns `PAM_IGNORE`, the password prompt follows, no camera is opened) when:

- `PAM_RHOST` names another host (not empty, `localhost`, `127.0.0.1`, `::1` or this machine's hostname), or
- the logind session of the process that asked for authentication is remote. This catches `sudo` over SSH, which sets no remote `PAM_RHOST`.

Otherwise the person at the desk could unlock a session opened from elsewhere. Known limits: a `tmux` or `screen` attached over SSH to a server started locally still belongs to the local session, and a process started outside the session (for example `systemd-run --user`) has no remote session to detect.

## Failed tries and `PAM_IGNORE`

When face login could not even try (no face seen in any frame, too dark, camera busy or unplugged), the module returns `PAM_IGNORE`, not `PAM_AUTH_ERR`, so the run is not counted as a failed login. A face that was seen but not recognized, a face rejected by anti-spoofing, and running out of time still return `PAM_AUTH_ERR`.

## Login screen and keyring

If Biopass is enabled for your login screen (GDM, SDDM, LightDM, ...), the login keyring (GNOME Keyring or oo7) or KWallet stays locked because no password is typed. Save your password in the app to unlock it. See [Keyring.md](Keyring.md).

## Slow unlock on GNOME

GNOME shows each PAM message for at least 2 seconds and unlocks only after the last one. Biopass sends one message when scanning starts, such as "Looking for you...". In sequential mode, each method sends its own. At the login screen, it also sends "Hello, <user>!" after a match.

To shorten the messages, set `GDM_MESSAGE_TIME_MULTIPLIER`. For example, `0.25` turns 2 seconds into 0.5:

```bash
echo 'GDM_MESSAGE_TIME_MULTIPLIER=0.25' | sudo tee /etc/environment.d/90-gdm-messages.conf
```

Log out and back in for the lock screen. Reboot for the login screen. To check it:

```bash
tr '\0' '\n' < /proc/$(pgrep -u "$USER" -x gnome-shell)/environ | grep GDM_MESSAGE_TIME_MULTIPLIER
```

Other options:

- The `quiet` module option turns off Biopass messages.
- GNOME's own fingerprint login adds another message and holds the fingerprint reader, so Biopass can't use it. To turn it off:

    ```bash
    gsettings set org.gnome.login-screen enable-fingerprint-authentication false
    sudo -u gdm dbus-run-session gsettings set org.gnome.login-screen enable-fingerprint-authentication false
    ```
