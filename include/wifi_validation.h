#pragma once
#include <stddef.h>
#include <string.h>

namespace network {
inline bool validSsid(const char* value) {
    const size_t n=strlen(value);return n>0&&n<=32;
}
inline bool validPassword(const char* value) {
    const size_t n=strlen(value);
    if(n==0||(n>=8&&n<=63))return true;
    if(n!=64)return false;
    for(size_t i=0;i<n;i++)if(!((value[i]>='0'&&value[i]<='9')||
        (value[i]>='a'&&value[i]<='f')||(value[i]>='A'&&value[i]<='F')))return false;
    return true;
}
}
