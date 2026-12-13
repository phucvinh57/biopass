# PAM module for FaceID login

Reference: https://www.redhat.com/en/blog/pluggable-authentication-modules-pam.

Linux Pluggable Authentication Modules (PAM) lets an administrator configure how users authenticate. Biopass uses it for face and fingerprint login in `sshd`, `sudo`, `ftpd` and other services.

## Dev guide

After compiling `libbiopass_pam.so`, copy it to `/lib/security/`:

```bash
sudo mkdir -p /lib/security
sudo cp ./build/auth/libbiopass_pam.so /lib/security/
```

Add the following line on the top of your distro PAM include file (`/etc/pam.d/common-auth` on Debian/Ubuntu or `/etc/pam.d/system-auth` on Fedora):

```bash
auth    required libbiopass_pam.so
account required libbiopass_pam.so
```

> WARNING: This can break `sudo` and lock you out. Test in a VM and keep a root shell open (see "System Lockout Warnings" in [CONTRIBUTING.md](../../CONTRIBUTING.md)).
