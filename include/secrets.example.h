#pragma once
// Copy to secrets.h locally. Never commit credentials.
#define ROAMER_WIFI_SSID ""
#define ROAMER_WIFI_PASSWORD ""
// Optional manual test override. Leave empty to tune real catalogue stations.
// Override must be direct HTTP(S) MP3, not a website, playlist, AAC or HLS.
// For repeatable lab tests: http://YOUR_COMPUTER_LAN_IP:8766/stream.mp3
#define ROAMER_STREAM_URL ""
#define ROAMER_BITRATE_HINT 128
// Optional companion relay base URL on your LAN/NAS/VPS (plain HTTP or HTTPS).
// Run: python3 tools/preview_server.py --bind 0.0.0.0 --port 8767
// Leave empty for standalone direct streaming; press R on device to toggle.
#define ROAMER_RELAY_URL ""
