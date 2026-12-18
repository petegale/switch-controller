# PlatformIO pre-build script: the password for updates and the log over Wi-Fi.
# Kept in ota_password.txt (not in git); made at random the first time.
import os, secrets
Import("env")

path = os.path.join(env.subst("$PROJECT_DIR"), "ota_password.txt")
if not os.path.exists(path):
    with open(path, "w") as f:
        f.write(secrets.token_urlsafe(12) + "\n")
with open(path) as f:
    password = f.read().strip()
env.Append(CPPDEFINES=[("OTA_PASSWORD", env.StringifyMacro(password))])
