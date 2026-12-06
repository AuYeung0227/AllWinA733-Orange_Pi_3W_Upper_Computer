#include "screen_enroll.h" /* 触屏仅操作子进程，不在 UI 线程阻塞蓝牙。 */
#include <errno.h> /* 区分暂时无数据与管道错误。 */
#include <fcntl.h> /* 给读取端设置非阻塞。 */
#include <limits.h> /* 同目录程序路径上限。 */
#include <signal.h> /* 退出时只通知本进程启动的子进程。 */
#include <stdio.h> /* 格式化槽位、人物与显示信息。 */
#include <string.h> /* 识别子进程输出的固定事件。 */
#include <sys/wait.h> /* 非阻塞回收登记程序。 */
#include <time.h> /* 获取单调时钟。 */
#include <unistd.h> /* 创建管道并执行程序。 */
/* 作用  为面板登记超时提供单调时钟。
 * 输入  无。
 * 输出  返回单调时钟的毫秒数，读时钟失败返回 0。 */
int64_t screen_mono_ms(void)
{
    struct timespec ts; /* 保存不受校时影响的时钟读数。 */
    if (clock_gettime(CLOCK_MONOTONIC,&ts)) /* 获取失败不启动倒计时。 */
        return 0; /* 供界面继续显示文字。 */
    return (int64_t)ts.tv_sec*1000+ts.tv_nsec/1000000; /* 将秒和纳秒统一为毫秒。 */
}
/* 作用  启动独立的眼镜声纹登记程序。
 * 输入  登记状态、录音根和眼镜地址。
 * 输出  成功记录子进程和状态并返回 0，启动失败返回 -1。 */
int screen_enroll_launch(struct screen_enroll *e,const char *root,const char *eye)
{
    int fds[2]; /* 子进程向面板报告状态。 */
    char program[PATH_MAX],slot[8],person[24],*slash; /* 同一安装目录下的登记程序。 */
    ssize_t n=readlink("/proc/self/exe",program,sizeof(program)-1); /* 不依赖当前工作目录。 */
    if (n<0 || n>=(ssize_t)sizeof(program)-1 || !eye || e->pid>0) /* 不启动重复请求。 */
        return -1; /* 保持原面板运行。 */
    e->speech_short=0; /* 新会话清除上次重录提示。 */
    e->request=0; /* 点击开始即清空上次登记号。 */
    program[n]='\0'; /* 读链接的结果没有终止符。 */
    slash=strrchr(program,'/'); /* 定位同级程序。 */
    if (!slash || (size_t)(slash-program)+sizeof("/smartglass_enroll")>sizeof(program)) /* 核验替换路径空间。 */
        return -1; /* 无法正常定位安装目录。 */
    strcpy(slash,"/smartglass_enroll"); /* 进入版本配套的登记入口。 */
    snprintf(slot,sizeof(slot),"%d",e->slot); /* 传入用户明确选择的槽。 */
    snprintf(person,sizeof(person),"%d",e->person); /* 零表示新建人物。 */
    if (pipe(fds)) /* 建立进程间单向进度通知。 */
        return -1; /* 无须清理子进程。 */
    e->pid=fork(); /* 界面继续处理触摸。 */
    if (!e->pid) { /* 这个分支专门运行登记 CLI。 */
        close(fds[0]); /* 子进程不读取自己的进度。 */
        if (dup2(fds[1],STDOUT_FILENO)<0) /* 将标准输出交给面板。 */
            _exit(126); /* 无法报告过程状态。 */
        close(fds[1]); /* 只保留标准输出副本。 */
        execl(program,program,root,eye,slot,person,e->replace?"--replace":(char *)NULL,(char *)NULL); /* 直接传参数避免 Shell 解释。 */
        _exit(127); /* 可执行文件未安装时返回失败。 */
    }
    close(fds[1]); /* 父进程只读取。 */
    if (e->pid<0) { /* 无法创建工作进程。 */
        close(fds[0]); /* 回收剩余管道端。 */
        e->pid=0; /* 可以稍后重试。 */
        return -1; /* 面板显示失败。 */
    }
    e->fd=fds[0]; /* 由面板事件循环读取。 */
    fcntl(e->fd,F_SETFL,O_NONBLOCK); /* 更新过程不会阻塞 UI。 */
    fcntl(e->fd,F_SETFD,FD_CLOEXEC); /* 不让后续播放子进程继承。 */
    e->started=0; /* 眼镜确认之前不计 20 秒。 */
    e->used=0; /* 清除之前半行。 */
    snprintf(e->status,sizeof(e->status),"正在连接并核验眼镜"); /* 等待固件能力与准备结果。 */
    return 0; /* 子进程正常启动。 */
}
/* 作用  读取登记事件并检查登记子进程是否退出。
 * 输入  登记状态。
 * 输出  状态发生变化返回非零，否则返回 0。 */
int screen_enroll_update(struct screen_enroll *e)
{
    char buf[256]; /* 单次读取的进度片段。 */
    int st=0,changed=0; /* 子进程退出信息和重绘标志。 */
    if (e->pid<=0) /* 空闲面板不读取管道。 */
        return 0; /* 不需要重绘。 */
    ssize_t n; /* 非阻塞读取可能分成多次。 */
    while ((n=read(e->fd,buf,sizeof(buf)))>0) { /* 清空本次已到达的进度。 */
        for (ssize_t i=0;i<n;i++) { /* 只解析以换行结尾的消息。 */
            if (buf[i]=='\n') { /* 完整事件已经到达。 */
                e->line[e->used]=0; /* 便于安全比较字符串。 */
                if (!strcmp(e->line,"@ENROLL CAPTURING")) { /* 只有眼镜确认后的事件才开始倒计时。 */
                    e->started=1; /* 持续更新剩余时间。 */
                    e->start_ms=screen_mono_ms(); /* 使用单调时间。 */
                    changed=1; /* 页面立即显示采集状态。 */
                }
                if (!strncmp(e->line,"@ENROLL SESSION ",16)) /* 仅从本进程管理的管道接收会话号。 */
                    (void)sscanf(e->line+16,"%lld",&e->request); /* 用数据库实际编号查询提取结果。 */
                if (!strcmp(e->line,"@ENROLL SPEECH_SHORT")) /* 设备给出有效语音不足的真实回执。 */
                    e->speech_short=1; /* 退出时保留重录原因。 */
                e->used=0; /* 接收下一行。 */
            } else if (e->used+1<sizeof(e->line)) /* 限制日志行长度。 */
                e->line[e->used++]=buf[i]; /* 保留完整的状态事件。 */
        }
    }
    if (waitpid(e->pid,&st,WNOHANG)==e->pid) { /* 仅回收本面板的登记。 */
        snprintf(e->status,sizeof(e->status),"%s",WIFEXITED(st)&&!WEXITSTATUS(st)?"样本已保存，等待提取声纹":e->speech_short?"有效语音不足，请单人对眼镜说话 20 秒后重录":"登记未完成，请核对连接、槽位或有效语音"); /* 明确本机阶段。 */
        close(e->fd); /* 子进程不会再报告进度。 */
        e->fd=-1; /* 后续不会重复关闭。 */
        e->pid=0; /* 释放互斥界面。 */
        e->started=0; /* 停止倒计时。 */
        changed=1; /* 显示终态。 */
    }
    return changed; /* 只在状态变化时重绘。 */
}
/* 作用  关闭登记通道并回收登记子进程。
 * 输入  登记状态。
 * 输出  原地清理进程与描述符，无返回值。 */
void screen_enroll_close(struct screen_enroll *e)
{
    if (e->pid>0) { /* 仅终止由面板启动的进程。 */
        kill(e->pid,SIGTERM); /* 请求按会话中止。 */
        while (waitpid(e->pid,NULL,0)<0 && errno==EINTR) { /* 在退出阶段确保回收。 */
            continue; /* 中断后继续等待。 */
        }
        close(e->fd); /* 丢弃未显示的进度。 */
        e->pid=0; /* 防止重复回收。 */
    }
}
