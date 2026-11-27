# PotatoCam — A9_CAM

Target: BK7252 / A9_B_V1_3 / OV7691 (PID 0x7691, MID 0x7FA2).

TEST 3 is experimental source code based on Apache02/bk7252-cam v0.4.0, commit `4c1f2745f5a3c519c23df685c0c36972e8ec7e39`. The CI build must pass before a BIN is available. Hardware validation is separate. Flash only the application CRC image at physical `0x11000`; preserve the original bootloader and backups.

GitHub Actions builds the firmware on Linux. No WSL or Docker is required on the user's Windows PC. Download the artifact from the successful Actions run. Audio and SD are research items, not implemented yet. Do not expose unauthenticated HTTP/Telnet to the Internet.

Upstream: https://github.com/Apache02/bk7252-cam
