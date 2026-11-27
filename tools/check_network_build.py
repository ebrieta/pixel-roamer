"""Verify the generated SDK configuration and source-built network archive."""
import json
import pathlib
import re
import argparse
parser=argparse.ArgumentParser()
parser.add_argument("--report",default="network-config.json",help="verification JSON filename")
args=parser.parse_args()

root=pathlib.Path(__file__).resolve().parents[1]
build=root/".pio/build/cardputer_adv_net"
header=(build/"config/sdkconfig.h").read_text()
expected={
    "CONFIG_LWIP_TCP_WND_DEFAULT":17232,
    "CONFIG_LWIP_TCP_RECVMBOX_SIZE":14,
    "CONFIG_LWIP_TCP_OOSEQ_MAX_PBUFS":8,
    "CONFIG_LWIP_TCPIP_TASK_AFFINITY_CPU0":1,
    "CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM":12,
    "CONFIG_ESP32_WIFI_RX_BA_WIN":10,
    "CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN":16384,
    "CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN":4096,
    "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE":1,
    "CONFIG_ESP32S3_DEFAULT_CPU_FREQ_MHZ":240,
}
for key,value in expected.items():
    match=re.search(r"^#define "+key+r" (\d+)$",header,re.M)
    assert match and int(match[1])==value,(key,match[1] if match else "missing")
assert (build/"esp-idf/lwip/liblwip.a").is_file(),"Missing source-built lwIP archive"
assert (build/"firmware.bin").is_file(),"Missing application image"
report={"sdkconfig":expected,"networkArchive":"esp-idf/lwip/liblwip.a",
        "appBytes":(build/"firmware.bin").stat().st_size}
(root/"verification"/args.report).write_text(json.dumps(report,indent=2)+"\n")
print("PASS: source-built network archive, TCP window, mailbox, TLS and CPU configuration")
