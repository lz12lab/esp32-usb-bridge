#include "bridge_discovery.h"
#include "bridge_platform.h"
#include "bridge_tunnel.h"
#include "discovery_protocol.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <stdint.h>
static void discovery_task(void *arg) {
    int fd=(int)(intptr_t)arg;
    bridge_discovery_rate_t rate={0};
    for(;;) {
        uint8_t data[21];struct sockaddr_in source={0};socklen_t length=sizeof(source);
        int n=recvfrom(fd,data,sizeof(data),0,(struct sockaddr *)&source,&length);
        if(n<0){vTaskDelay(pdMS_TO_TICKS(20));continue;}
        uint32_t local,mask;
        if(source.sin_family!=AF_INET || !source.sin_port || !bridge_lan_subnet(&local,&mask) ||
           !bridge_discovery_query_valid(data,(size_t)n,source.sin_addr.s_addr,local,mask) ||
           !bridge_discovery_allow(&rate,(uint32_t)(esp_timer_get_time()/1000)))continue;
        char reply[256];
        int size=bridge_discovery_format(reply,sizeof(reply),data+4,bridge_device_id(),bridge_hostname(),bridge_tunnel_state());
        if(size>0)sendto(fd,reply,(size_t)size,0,(struct sockaddr *)&source,length);
    }
}
esp_err_t bridge_discovery_start(void) {
    int fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if(fd<0)return ESP_FAIL;
    struct sockaddr_in address={.sin_family=AF_INET,.sin_port=htons(3242),.sin_addr={.s_addr=INADDR_ANY}};
    struct timeval timeout={.tv_sec=1};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    if(bind(fd,(struct sockaddr *)&address,sizeof(address))<0 ||
       xTaskCreate(discovery_task,"bridge_discover",4096,(void *)(intptr_t)fd,3,NULL)!=pdPASS) {
        close(fd);return ESP_FAIL;
    }
    return ESP_OK;
}
