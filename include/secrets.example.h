#pragma once
// Copy to secrets.h locally. Never commit credentials.
#define ROAMER_WIFI_SSID ""
#define ROAMER_WIFI_PASSWORD ""
// Optional manual test override. Leave empty to tune real catalogue stations.
// Override must be direct HTTP(S) MP3, not a website, playlist, AAC or HLS.
// For repeatable lab tests: http://YOUR_COMPUTER_LAN_IP:8766/stream.mp3
#define ROAMER_STREAM_URL ""
#define ROAMER_BITRATE_HINT 128
