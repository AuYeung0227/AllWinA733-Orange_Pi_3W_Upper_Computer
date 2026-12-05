#ifndef SCREEN_ENROLL_H
#define SCREEN_ENROLL_H
#include <stdint.h> /* 单调时钟决定倒计时。 */
#include <sys/types.h> /* 只管理本面板启动的登记进程。 */
struct screen_enroll {
    pid_t pid; /* 零表示没有进行中的登记进程。 */
    int fd,started,slot,person,replace,pending,reconnect,speech_short; /* 选中的人物、槽位及运行状态。 */
    int64_t start_ms; /* 眼镜确认开始后才启动倒计时。 */
    long long request; /* 收音程序返回的本地登记编号。 */
    char status[160],line[160]; /* 操作反馈和半行消息。 */
    size_t used; /* 已缓存的字节数。 */
};
int screen_enroll_launch(struct screen_enroll *e,const char *root,const char *eye); /* 从本程序旁启动专用登记进程。 */
int screen_enroll_update(struct screen_enroll *e); /* 非阻塞接收子进程进度。 */
void screen_enroll_close(struct screen_enroll *e); /* 面板退出时取消尚未完成的请求。 */
int64_t screen_mono_ms(void); /* 毫秒数只用于倒计时与界面刷新。 */
#endif
