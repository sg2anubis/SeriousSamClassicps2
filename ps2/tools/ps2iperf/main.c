// PS2IPERF: two one-way iPerf 2 TCP compatibility streams.
#include <stdio.h>
#include <unistd.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#ifdef HOST_TEST
#include <time.h>
#include <sys/socket.h>
#define PRINT printf
#define VM "127.0.0.1"
#define LOCAL "127.0.0.2"
#define PORT 15001
static unsigned ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (unsigned)(t.tv_sec*1000u+t.tv_nsec/1000000);
}
#else
#include <kernel.h>
#include <timer.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <debug.h>
#include <netman.h>
#include <ps2ip.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <sbv_patches.h>
#define PRINT scr_printf
#define VM "10.10.12.2"
#define LOCAL "10.10.12.3"
#define PORT 5001
static unsigned ms(void) { return (unsigned)(GetTimerSystemTime()/(kBUSCLK/1000)); }
#define MODULE(n) do { extern unsigned char n##_irx[]; extern unsigned int size_##n##_irx; \
 int rc=-1,id=SifExecModuleBuffer(n##_irx,size_##n##_irx,0,NULL,&rc); \
 PRINT("  " #n "  id %d  start %d\n",id,rc); if(id<0 || rc!=0) return -1; } while(0)
static int network(void) {
    SifLoadFileInit();
    SifInitIopHeap();
    sbv_patch_enable_lmb();
    MODULE(DEV9);
    MODULE(NETMAN);
    MODULE(SMAP);
    struct ip4_addr ip,mask,gw;
    IP4_ADDR(&ip,10,10,12,3);
    IP4_ADDR(&mask,255,255,255,0);
    IP4_ADDR(&gw,0,0,0,0);
    if(NetManInit()<0 || ps2ipInit(&ip,&mask,&gw)<0) return -1;
    PRINT("\n  Waiting for Ethernet...\n");
    for(int i=0;i<300;i++) {
        if(NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS,NULL,0,NULL,0)==NETMAN_NETIF_ETH_LINK_STATE_UP) {
            int mode=NetManIoctl(NETMAN_NETIF_IOCTL_ETH_GET_LINK_MODE,NULL,0,NULL,0);
            mode &= ~NETMAN_NETIF_ETH_LINK_DISABLE_PAUSE;
            PRINT("  Link up   %s\n",mode==NETMAN_NETIF_ETH_LINK_MODE_100M_FDX?"100 full":
              mode==NETMAN_NETIF_ETH_LINK_MODE_100M_HDX?"100 half":
              mode==NETMAN_NETIF_ETH_LINK_MODE_10M_FDX?"10 full":
              mode==NETMAN_NETIF_ETH_LINK_MODE_10M_HDX?"10 half":"unknown mode");
            usleep(500000);
            return 0;
        }
        usleep(100000);
    }
    PRINT("  No link after 30 seconds.\n");
    return -1;
}
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>

static char buf[32768] __attribute__((aligned(64)));
static struct sockaddr_in endpoint(const char *host,unsigned port) {
    struct sockaddr_in a={0};
    a.sin_family=AF_INET;
    a.sin_port=htons(port);
    a.sin_addr.s_addr=inet_addr(host);
    return a;
}
static int fail(const char *what) {
    PRINT("\n  ERROR  %s   errno %d\n",what,errno);
    return -1;
}
static int readable(int s,int seconds) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s,&set);
    struct timeval timeout={seconds,0};
    return select(s+1,&set,NULL,NULL,&timeout);
}
static int stream(int s,int tx) {
    unsigned start=ms(),last=start;
    uint64_t total=0;
    for(;;) {
        if(tx && ms()-start>=10000) break;
        if(!tx && (ms()-start>20000 || readable(s,5)<=0)) return fail("receive timeout");
        int n=tx?send(s,buf,sizeof(buf),0):recv(s,buf,sizeof(buf),0);
        if(n<0) return fail(tx?"send":"receive");
        if(n==0) break;
        total+=n;
        unsigned now=ms();
        if(now-last>=2000) {
            unsigned rate=(unsigned)(total*8/(now-start));
            PRINT("  %s %2u s  %u.%02u Mbps\n",tx?"TX":"RX",(now-start)/1000,rate/1000,(rate%1000)/10);
            last=now;
        }
    }
    unsigned elapsed=ms()-start;
    if(!total || elapsed<9000) return fail("short transfer");
    unsigned rate=(unsigned)(total*8/elapsed);
    PRINT("  %s AVG  %u.%02u Mbps  %u KiB / %u ms\n",tx?"TX":"RX",rate/1000,(rate%1000)/10,(unsigned)(total/1024),elapsed);
    return 0;
}
static int run(void) {
    struct sockaddr_in local=endpoint(LOCAL,PORT),vm=endpoint(VM,PORT),src=endpoint(LOCAL,0);
    int listener=socket(AF_INET,SOCK_STREAM,0);
    if(listener<0 || bind(listener,(struct sockaddr*)&local,sizeof(local))<0 || listen(listener,1)<0)
        return fail("listen");
    PRINT("\n  " LOCAL "  <->  " VM "   TCP %d\n",PORT);
    PRINT("  Connecting to Ubuntu iperf 2...\n");
    int out=socket(AF_INET,SOCK_STREAM,0);
    if(out<0 || bind(out,(struct sockaddr*)&src,sizeof(src))<0 ||
        connect(out,(struct sockaddr*)&vm,sizeof(vm))<0) return fail("Ubuntu connection");
    memset(buf,0,sizeof(buf));
    if(stream(out,1)<0) {close(out);return -1;}
    close(out);
    PRINT("\n  Waiting for Ubuntu download...\n");
    if(readable(listener,30)<=0) return fail("download timeout");
    struct sockaddr_in peer={0};
    socklen_t len=sizeof(peer);
    int in=accept(listener,(struct sockaddr*)&peer,&len);
    close(listener);
    if(in<0 || peer.sin_addr.s_addr!=vm.sin_addr.s_addr) return fail("unexpected peer");
    int rc=stream(in,0);
    close(in);
    return rc;
}
int main(void) {
#ifndef HOST_TEST
    sceSifInitRpc(0);
    while(!SifIopReset("",0)) {}
    while(!SifIopSync()) {}
    sceSifInitRpc(0);
    init_scr();
    scr_setCursor(0);
    PRINT("\n  PS2IPERF  /  01    TCP BENCHMARK\n\n");
    int rc=network();
    if(!rc) rc=run();
    PRINT("\n  %s   Reset to exit.\n",rc?"TEST INCOMPLETE":"TEST COMPLETE");
    for(;;) SleepThread();
#else
    return run()!=0;
#endif
}
