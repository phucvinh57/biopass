"""Export the public key used by the production package repositories."""

from contextlib import contextmanager
import os
from pathlib import Path
import re
import subprocess
import tempfile


def command(*args, **kwargs):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, **kwargs).stdout


@contextmanager
def signing_key():
    fingerprint = os.environ["PACKAGE_SIGNING_FINGERPRINT"].upper()
    if not re.fullmatch(r"[A-F0-9]{40}", fingerprint):
        raise ValueError("PACKAGE_SIGNING_FINGERPRINT must be a full OpenPGP fingerprint")
    private_key = os.environ.pop("PACKAGE_SIGNING_KEY").encode()
    with tempfile.TemporaryDirectory(prefix="biopass-gnupg-", dir=os.environ.get("RUNNER_TEMP")) as keyring:
        previous_home = os.environ.get("GNUPGHOME")
        os.environ["GNUPGHOME"] = keyring
        try:
            command("gpg", "--batch", "--no-tty", "--import", input=private_key)
            keys = command("gpg", "--batch", "--with-colons", "--list-secret-keys", fingerprint)
            primary = next((line.split(":")[9] for line in keys.decode().splitlines() if line.startswith("fpr:")), None)
            if primary != fingerprint:
                raise ValueError("PACKAGE_SIGNING_FINGERPRINT must match the imported primary key")
            public_key = command("gpg", "--batch", "--armor", "--export", fingerprint)
            if not public_key:
                raise ValueError("Could not export the production public key")
            yield fingerprint, public_key
        finally:
            subprocess.run(("gpgconf", "--kill", "gpg-agent"), check=False)
            if previous_home is None:
                os.environ.pop("GNUPGHOME")
            else:
                os.environ["GNUPGHOME"] = previous_home


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with signing_key() as (_, public_key):
        args.output.write_bytes(public_key)
