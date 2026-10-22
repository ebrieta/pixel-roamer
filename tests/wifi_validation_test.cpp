#include "wifi_validation.h"
#include <assert.h>
#include <string>
#include <stdio.h>

int main(){
    using namespace network;
    assert(!validSsid(""));
    assert(validSsid("My Network 2.4G"));
    assert(validSsid(std::string(32,'s').c_str()));
    assert(!validSsid(std::string(33,'s').c_str()));
    assert(validPassword("")); // open network
    assert(!validPassword("short"));
    assert(validPassword("8 chars!"));
    assert(validPassword(std::string(63,'!').c_str()));
    assert(!validPassword(std::string(64,'!').c_str()));
    assert(validPassword(std::string(64,'a').c_str())); // raw WPA PSK
    assert(!validPassword(std::string(65,'a').c_str()));
    puts("PASS: SSID byte limits, open Wi-Fi, passphrase and hexadecimal PSK validation");
}
