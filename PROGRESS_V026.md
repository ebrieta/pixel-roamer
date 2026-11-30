# v0.26 companion suite

- [x] Review v0.25 docs and relay, catalog, device and test entry points. Branch from clean main.
- [x] Globe, directory, live metrics and device presets. Globe math and Relay API suites passed.
- [x] Persistent schedules, recordings, playback and clips. Mock MP3/ADTS, waveform, byte ranges, clips and restart verified.
- [x] Catalog audit CLI, HTML report and firmware seed export. 28k+ input enumeration, paced Mock probes and generated C++ header verified.
- [x] Deployment docs and Compose config validated. ESP32-S3 build and network config passed. Existing firmware checksums all pass.
- [x] Host regression passed with 20 C++ UBSan runs, 7 Python suites, 4 Node suites, and both Helix fixture tests.
- [x] Chrome passed at 1440×1000, 768×1024, 390×844 and 320×720. Screenshots and build verification are in `verification/v0.26/`.

Recording, device synchronization and catalog probing were verified with local fixtures.
