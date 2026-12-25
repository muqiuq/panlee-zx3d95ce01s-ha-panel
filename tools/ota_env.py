"""PlatformIO script of [env:ota]: hands the web password from platformio.local.ini to tools/ota.sh.

It goes through the environment, so any character works and it does not show up in the build output.
"""
Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

password = env.GetProjectConfig().get("ota", "password", "")  # noqa: F821
if password:
    env["ENV"]["PANEL_PASSWORD"] = password  # noqa: F821
