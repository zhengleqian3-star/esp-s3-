/* Answer address lookups from phones on the setup hotspot until setup finishes. */
static atomic_bool portal_active;
static void portal_dns(void *unused){
    struct sockaddr_in ap={.sin_family=AF_INET,.sin_port=htons(53)};
    ap.sin_addr.s_addr=inet_addr("192.168.4.1");
    int sock=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if(sock>=0 && bind(sock,(struct sockaddr *)&ap,sizeof ap)==0){
        struct timeval timeout={.tv_sec=1};
        setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
        while(portal_active){
            uint8_t buf[528];
            struct sockaddr_in peer;socklen_t len=sizeof peer;
            int n=recvfrom(sock,buf,512,0,(struct sockaddr *)&peer,&len);
            if(n<17 || (buf[2]&0xf8) || buf[4]!=0 || buf[5]!=1)continue;
            int end=12;
            while(end<n && buf[end]>0 && buf[end]<=63)end+=1+buf[end];
            if(end+5>n || buf[end]!=0 || buf[end+3]!=0 || buf[end+4]!=1)continue;
            bool ipv4=buf[end+1]==0 && buf[end+2]==1;
            int used=end+5;
            buf[2]=0x84|(buf[2]&1);buf[3]=0;memset(buf+6,0,6);
            if(ipv4){
                const uint8_t answer[]={0xc0,12,0,1,0,1,0,0,0,0,0,4,192,168,4,1};
                buf[7]=1;memcpy(buf+used,answer,sizeof answer);used+=sizeof answer;
            }
            sendto(sock,buf,used,0,(struct sockaddr *)&peer,len);
        }
    }
    if(sock>=0)close(sock);
    dns_running=false;
    vTaskDelete(NULL);
}
static bool portal_address(const struct sockaddr_storage *address){
    uint32_t ap=inet_addr("192.168.4.1");
    if(address->ss_family==AF_INET){
        const struct sockaddr_in *v4=(const struct sockaddr_in *)address;
        return v4->sin_addr.s_addr==ap;
    }
#if CONFIG_LWIP_IPV6
    if(address->ss_family==AF_INET6){
        const struct sockaddr_in6 *v6=(const struct sockaddr_in6 *)address;
        const uint8_t *bytes=(const uint8_t *)&v6->sin6_addr;
        static const uint8_t mapped[12]={0,0,0,0,0,0,0,0,0,0,0xff,0xff};
        return !memcmp(bytes,mapped,sizeof mapped)&&!memcmp(bytes+12,&ap,sizeof ap);
    }
#endif
    return false;
}
static bool portal_request(httpd_req_t *r){
    struct sockaddr_storage address={0};
    socklen_t len=sizeof address;
    return getsockname(httpd_req_to_sockfd(r),(struct sockaddr *)&address,&len)==0 && portal_address(&address);
}
static esp_err_t portal_redirect(httpd_req_t *r,httpd_err_code_t error){
    if(!portal_request(r))return httpd_resp_send_err(r,403,"AP only");
    httpd_resp_set_status(r,"302 Found");httpd_resp_set_hdr(r,"Location","http://192.168.4.1/");
    return httpd_resp_sendstr(r,"Wi-Fi setup");
}
