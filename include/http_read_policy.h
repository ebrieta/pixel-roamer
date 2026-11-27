#pragma once
#include <errno.h>

namespace roamer_audio {
enum class HttpRead {Data, End, Timeout, Failed};
struct HttpReadResult {HttpRead kind;int error;};

inline HttpReadResult classifyHttpRead(int count,int socketError,bool complete,int timeoutResult) {
    if(count>0)return {HttpRead::Data,0};
    if(count==0)return {HttpRead::End,complete?0:-5};
    if(count==timeoutResult||socketError==EAGAIN||socketError==EWOULDBLOCK||socketError==ETIMEDOUT)
        return {HttpRead::Timeout,0};
    return {HttpRead::Failed,socketError?socketError:-5};
}
}
