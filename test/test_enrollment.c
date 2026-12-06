#include "voice_store.h" /* 验证持久化的人物和槽位状态。 */
#include "enroll_capture.h" /* 核对真实解码收包及序号回绕。 */
#include "protocol.h" /* 构造协议允许的 Opus 通知。 */
#include <assert.h> /* 测试失败立即指出具体断言。 */
#include <fcntl.h> /* 打开独立测试目录。 */
#include <string.h> /* 构造固件快照。 */
#include <sys/socket.h> /* 使用本地包 socket 替代无线链路。 */
#include <unistd.h> /* 释放本用例的资源。 */

/* 作用  验证眼镜登记数据、回执与本地声纹库的一致性。
 * 输入  命令行指定的临时录音根。
 * 输出  通过返回 0，断言失败终止。 */
int main(int argc,char **argv)
{
    struct voice_store s; /* 独立测试库。 */
    struct enroll_capture c; /* 实际运行音频线程。 */
    char dir[PATH_MAX]; /* 本轮登记目录。 */
    sqlite3_int64 key; /* 验证新建人物和登记同事务。 */
    int fd,pair[2]; /* 目录与本地通知通道。 */
    uint8_t snap[50]={1,4,1,1},wire[]={0xff,0xff,0,0xf8,0xff,0xfe}; /* 两个正常的 Opus 静音帧用于测试传输完整性。 */
    assert(argc==2 && !voice_store_open(&s,argv[1])); /* 测试范围限制在调用者的新目录。 */
    assert(!voice_enroll_begin(&s,"test-device",1,0,dir,sizeof(dir),&key)); /* 准备新人物。 */
    fd=open(dir,O_RDONLY|O_DIRECTORY|O_CLOEXEC); /* 由目录描述符定位本次文件。 */
    assert(fd>=0 && !socketpair(AF_UNIX,SOCK_SEQPACKET,0,pair)); /* 保留包边界。 */
    assert(!enroll_capture_start(&c,fd,pair[1],1)); /* 真正创建空 WAV 和解码器。 */
    for (unsigned i=0;i<1000;i++) { /* 产生真正 20 秒的连续有效 Opus 包，不开启扬声器。 */
        uint16_t sequence=(uint16_t)(65535u+i); /* 第一次递增恰好回绕。 */
        wire[0]=(uint8_t)sequence; /* 请求号低字节。 */
        wire[1]=(uint8_t)(sequence>>8); /* 请求号高字节。 */
        assert(send(pair[0],wire,sizeof(wire),0)==sizeof(wire)); /* 完整发送一帧。 */
    }
    assert(!enroll_capture_stop(&c,fd)); /* 结束时排空通知并持久化实际包序。 */
    enroll_put(snap+26,20000); /* 对应同段采集的毫秒边界。 */
    enroll_put(snap+30,1000); /* 设备记录的采集帧数。 */
    snap[42]=0xff; /* 首包低字节。 */
    snap[43]=0xff; /* 首包高字节。 */
    enroll_put(snap+44,3); /* 故意给错误计数。 */
    assert(enroll_capture_publish(fd,snap)<0); /* 缺包不能发布。 */
    enroll_put(snap+44,1000); /* 正确的固件提交数。 */
    assert(!enroll_capture_publish(fd,snap)); /* 成功封存 WAV。 */
    assert(!enroll_capture_publish(fd,snap)); /* 发布后掉电重查允许复核同一文件。 */
    assert(!voice_enroll_receipt(&s,key,1,2,0,1,1)); /* 先进入待提取状态。 */
    assert(!voice_set_name(&s,1,"测试")); /* 命名不改变人物编号。 */
    assert(voice_set_name(&s,999,"无此人")<0); /* 拒绝不存在的人物。 */
    close(pair[0]); /* 释放模拟发送端。 */
    close(pair[1]); /* 释放模拟接收端。 */
    close(fd); /* 释放登记目录。 */
    voice_store_close(&s); /* 提交已完成的数据。 */
    return 0; /* 全部断言通过。 */
}
