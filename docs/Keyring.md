# Keyring / KWallet / oo7 Unlock After Login

After logging in with your face or fingerprint, you may see *"The login keyring did not get unlocked"* (or a KWallet password prompt). This applies to GNOME Keyring, KWallet and [oo7](https://github.com/linux-credentials/oo7), the Secret Service that replaces GNOME Keyring on newer Fedora. The keyring is encrypted with your password, and a biometric login doesn't type it.

There are two fixes: save your password in Biopass, or skip Biopass at the login screen.

## Fix 1: save your password in Biopass

1. Open **Configuration** → **Keyring Unlock** in the Biopass app.
2. Click **Set up**, type your login password, choose whether to **Lock to Secure Boot settings**, and click **Save password**. Authenticate when asked.
3. Log out and log back in with your face or fingerprint. The keyring is unlocked.

The card shows whether a password is saved and whether it is locked to Secure Boot settings. **Replace** saves a new one. **Remove** deletes it.

### Requirements

- A TPM. Biopass uses TPM 2.0 (`/dev/tpmrm0`) when the computer has one. Most computers since about 2016 do, and you may need to enable it in the firmware. TPM 1.2 chips work through the `tcsd` daemon: install the `trousers` package and start `tcsd`. The release packages include TPM 1.2 support but don't depend on trousers: Biopass loads `libtspi.so.1` when it is installed. Builds from source need `-DBIOPASS_TPM12=ON` and the trousers headers. On Fedora/RHEL with SELinux enforcing the `biopass` module does not allow `tcsd`.
- A local account (not LDAP/SSSD).
- A password of at most 128 bytes.
- With SELinux enforcing (Fedora, RHEL): the `biopass` policy module, which the RPM installs. It lets the login screen's domain (`xdm_t`) open the TPM and read `/etc/shadow`. That applies to everything running as `xdm_t` (the display manager and its greeter), not only Biopass. Without it the Biopass log shows `cannot open /dev/tpmrm0` or `cannot read /etc/shadow`. Check with `sudo semodule -l | grep biopass`. Install it by hand with `sudo semodule -i /usr/share/biopass/selinux/biopass.cil`.
- The `authtok` PAM option. The Debian/Ubuntu package sets it. For manual setups see [PAM.md](PAM.md#module-options).
- A supported login screen: `gdm-password`, `sddm`, `plasmalogin`, `lightdm`, `login`, `greetd`, `lxdm`, `ly`. The GNOME lock screen and light-locker also work. `sudo`, `su`, polkit and lock screens that run as your user (KDE, swaylock, ...) never get the password.

### Changing your password

With the Debian/Ubuntu profile, changing your password with `passwd` also replaces the saved one and keeps its **Lock to Secure Boot settings** choice. GNOME Settings uses `passwd` for your own account. If replacing fails, `passwd` says so (GNOME Settings doesn't) and the login screen shows a short message after your next face or fingerprint login. Save the password again in the app.

### Save it again when

- Your password was changed without `passwd`: in KDE System Settings, by an admin in GNOME Settings, with `usermod -p` or `chpasswd -e`, or on a manual PAM setup without the `password` line ([PAM.md](PAM.md#module-options)).
- The TPM is cleared or replaced.
- **Lock to Secure Boot settings** is on (default) and Secure Boot is toggled, or a firmware or OS update changes its keys.

Until then, the login screen shows a short message and the keyring asks for its password as before. Your login itself is never affected.

### How it works

- **Saving:** the app runs `biopass-keyring` through `pkexec`. It checks the password against `/etc/shadow`, seals it with the TPM (TPM 2.0 first, TPM 1.2 as fallback) and stores it in `/var/lib/biopass/keyring/<uid>.sealed` (root-only). The app doesn't keep it. The readable, non-secret `<uid>.mode` beside it says whether the seal is locked to Secure Boot settings, so the app can show it.
- **Password change:** after `pam_unix` sets the new password, the PAM module's `password` rule hands it to `biopass-keyring update`, which checks it against `/etc/shadow` and seals it the same way. Only users who saved a password are affected. A failure never stops the password change.
- **Login:** after a biometric match, `biopass-helper` unseals the password, checks it again, and the PAM module sets `PAM_AUTHTOK`. `pam_gnome_keyring` / `pam_kwallet` / `pam_oo7` then use it as if you had typed it. On Fedora 45, `/usr/lib/pam.d/gdm-password` lists `pam_oo7.so` after `gdm-password-auth-substack`. Tested with `auth [success=done default=ignore] libbiopass_pam.so authtok` as the first `auth` line of `/etc/pam.d/gdm-password-auth-substack`. The RPM doesn't add that line (see [PAM.md](PAM.md#module-options)).
- **Unlocking the screen:** if you already have a desktop session, the keyring is already unlocked, so Biopass skips this step and unlocks faster. If the keyring stayed locked at login (autologin, or one of the messages above), the lock screen won't unlock it. Log out and back in.
- **Lock to Secure Boot settings** binds the seal to TPM PCR 7, which records the Secure Boot configuration.

### Security

- The sealed file is useless without this computer's TPM, so a copied disk doesn't reveal the password.
- With TPM 1.2, the password crosses the local `tcsd` socket to the daemon in clear, because TPM 1.2 cannot encrypt command parameters. TPM 2.0 encrypts it in the session. Treat access to `tcsd` as access to the saved password.
- Root on the running system can unseal it (root can also read what you type).
- PCR 7 binding stops booting a system with changed Secure Boot settings, but not a signed live USB on the same machine. Full-disk encryption covers that.

### Uninstall

`apt purge biopass` deletes all saved passwords (with every user's settings and faces, see [Data.md](Data.md)). `apt remove` and RPM uninstall keep them, so delete `/var/lib/biopass/keyring` by hand.

## Fix 2: skip Biopass at the login screen

Use this without a TPM or with a network account. You type your password at the login screen. Biopass still works elsewhere (for example `sudo`).

1. Find your login screen's PAM service:

   | Login screen | Service |
   | :--- | :--- |
   | GDM (GNOME) | `gdm-password` |
   | SDDM (KDE) | `sddm` |
   | Plasma Login Manager (KDE) | `plasmalogin` |
   | LightDM | `lightdm` |
   | greetd | `greetd` |
   | LXDM | `lxdm` |
   | Ly | `ly` |
   | Text console | `login` |

   Not listed? Check `ls /etc/pam.d/`. Use the exact service name, not `common-auth` / `system-auth`.

2. Add it in **Configuration** → **Strategy Settings** → **Ignored PAM Services** and click **Save**, e.g. `polkit-1, pkexec, gdm-password`. Or with `sudoedit /var/lib/biopass/users/$(id -u)/config.yaml`:

   ```yaml
   strategy:
     ignore_services:
       - polkit-1
       - pkexec
       - gdm-password
   ```

   This list replaces the default (`polkit-1`, `pkexec`), so keep those entries.

3. Log out and back in. The login screen asks for your password. `sudo true` still uses Biopass.

**Note:** on GNOME the lock screen also uses `gdm-password`, so this disables Biopass there too. The same goes for LightDM with light-locker. KDE's lock screen uses its own `kde` service and keeps working.
