# Megabonk NX web installer

This static page builds an SD card ZIP locally from the user's OpenBonk 0.1.45 runtime APK, 0.1.37 full data APK, and the official Megabonk NX v1.0.4 release ZIP. It does not contain or upload game files. The OBB is checked against the SHA-256 documented in the project README; runtime APK compatibility is checked by required paths, not by a complete APK hash. Use the exact versions specified in the main README.

Serve this directory over HTTPS, or locally with `python -m http.server 8000 --directory installer` and visit `http://localhost:8000/`. Desktop Chrome or Edge is required for the File System Access API and streaming raw DEFLATE. The OBB hash check can require over 1 GB of free RAM. The output ZIP is limited to 4 GiB; ZIP64 and split input archives are not supported.

For GitHub Pages, set the repository's Pages source to **GitHub Actions**. The included workflow publishes `installer/` when changes reach `main`, or can be run manually after the workflow is available in the default branch. The published address is shown in the Pages settings and deployment run.

Extract the completed ZIP to the SD card root. The package does not include configuration or saved games. The port generates `base.apk` on first launch. Launch via Title Override (hold R while opening an installed title).

Run the synthetic ZIP tests with `node installer/test.mjs` (Node.js 22+ and Python 3).
