#include "tcp_port.h"
#include <stdio.h>

int main(void)
{
    tcp_port_t port;
    int rc = tcp_open(&port, "rd6018-00025381.local", 502);
    printf("port open: %d\n",rc);
    if(rc !=0)
        return 1;
    unsigned char req[] = {0x00,0x01, 0x00,0x00, 0x00,0x06, 0x01, 0x03, 0x00,0x00, 0x00,0x04};
    int sent = tcp_write(&port,req, sizeof req);
    printf("sent: %d\n", sent);
    unsigned char resp[32];
    int result = tcp_read(&port,resp, 17, 2000);
    printf("result: %d \n", result);
    for (int i = 0; i < result; i++)
        printf("%02x ",resp[i]);
    tcp_close(&port);
}