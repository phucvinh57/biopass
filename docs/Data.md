# Where Biopass keeps its data

Nothing that decides a login is in your home folder. Settings, enrolled faces and AI models are in `/var/lib/biopass`, owned by root. `biopass-helper` runs as root during a login, so a file that any of your programs could rewrite must not be able to change who gets in.

Fingerprints are kept by fprintd (`/var/lib/fprint`).

## Layout

```text
/var/lib/biopass/                 0755 root:root
  models/<sha256>.onnx            0644 root:root   AI models, shared by all users, named by their hash
  users/                          0711 root:root
  users/<uid>/                    0750 root:root + ACL     only you can read it, only root can write it
    meta.yaml                     account name and a save counter
    config.yaml                   your settings
    models.yaml                   custom models you added (name, task, hash)
    faces/                        enrolled face images
  keyring/                        TPM-sealed login passwords (Keyring.md)
/var/log/biopass/<uid>/           0750 root:root + ACL     Debug Mode only
  <date>.log                      helper log
  debugs/                         failed or spoof-flagged face captures (.jpg)
```

A POSIX ACL entry for your account (`getfacl` shows it) lets you read your own files. It is not a group, so other accounts cannot read your faces even if they share your primary group. `/var` must be on a filesystem with ACLs (ext4, XFS and Btrfs have them).

Your home folder only holds the app window's cache and the theme you picked (`~/.local/share/com.ticklab.biopass`, written by the webview). The login never reads it.

## Changing it

- **Save** in the app writes your settings, new and removed faces and your model list in one step, through `pkexec biopass-store`. It asks for **your own password** every time. A save from a remote (SSH) session is refused. An administrator can run `sudo /usr/libexec/biopass/biopass-store reset --user NAME` to clear an account's data.
- **Install models** and adding a custom model put a file in `models/`, which every user's login may load, so they ask for an **administrator's password** (`pkexec biopass-models`). The file is checked first: its SHA-256 must match, it must be a real ONNX model, and it may not keep weights in a separate file.
- The theme needs no password.

To edit a file by hand, use `sudoedit /var/lib/biopass/users/$(id -u)/config.yaml`. The files must stay owned by root and not writable by anyone else, or the helper ignores them and the login asks for your password.

## Upgrading from 1.x

Installing 2.0.0 does not touch your data. **Face and fingerprint login are off** until you move it. Password login keeps working.

Run once per account:

```bash
sudo biopass-migrate
```

It moves your settings, faces and the built-in models into `/var/lib/biopass`, then deletes the old copies from your home folder. Files it could not move (a custom model, an unreadable face image) stay where they are. Options:

- `--user NAME`: migrate another account.
- `--keep`: leave the old files in the home folder.

Things to know:

- **Custom models are not moved.** Add them again in **AI Models**. If your settings used one, face login is turned off in the migrated settings until you pick a model.
- **Your values are kept as they are**, including thresholds lower than the defaults. The script and the app point those out.
- An account that already has data in `/var/lib/biopass` is left alone. You can run the script again any time.
- Downgrading to 1.x is not supported: it does not read `/var/lib/biopass`.

To start over, skip the script: open Biopass, set it up and press **Save**. Then delete the old files:

```bash
rm -rf ~/.config/com.ticklab.biopass ~/.local/share/com.ticklab.biopass/{faces,models,logs,debugs}
```

## Removing it

`apt purge biopass` deletes `/var/lib/biopass` and `/var/log/biopass`. `apt remove` and an RPM uninstall keep them, so delete them by hand. `sudo /usr/libexec/biopass/biopass-store gc` removes the data of accounts that no longer exist.

Debug Mode logs and captures are root-owned and never cleaned up automatically. Turn Debug Mode off when you are done and delete them with `sudo rm -r /var/log/biopass/$(id -u)`.
