"""Run interactively on the server. Only a digest is retained."""
import hashlib
import os
from pathlib import Path
import secrets
import sys

if __name__ == "__main__":
    if not sys.stdout.isatty():
        sys.exit("Run in a private interactive terminal.")
    path = Path(__file__).parent / "secrets" / "tokens"
    token = secrets.token_urlsafe(32)
    digest = hashlib.sha256(token.encode("ascii")).hexdigest()
    with path.open("a", encoding="ascii") as output:
        os.chmod(path, 0o600)
        os.chown(path, 10001, 10001)
        output.write(digest + "\n")
    print("ID", digest[:12])
    print("Client token (shown once)", token)
