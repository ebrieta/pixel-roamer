#pragma once
#include <esp_http_client.h>
#include <esp_idf_version.h>
#include "http_read_policy.h"

namespace roamer_audio {
inline HttpReadResult httpClientReadResult(esp_http_client_handle_t client,int count){
    bool complete=count==0&&esp_http_client_is_complete_data_received(client);
#if ESP_IDF_VERSION_MAJOR == 4
    // IDF 4's transport returns -1 on FIN and zero on a read poll timeout.
    if(count==0&&!complete)count=-ESP_ERR_HTTP_EAGAIN;
#endif
    return classifyHttpRead(count,count<0?esp_http_client_get_errno(client):0,
                            complete,-ESP_ERR_HTTP_EAGAIN);
}
}
