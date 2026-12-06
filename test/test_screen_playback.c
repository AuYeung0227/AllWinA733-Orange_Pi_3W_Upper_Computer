#include <assert.h> /* 核验本地播放状态与归档规则。 */
#include <stdio.h> /* 输出测试结果。 */
#include <string.h> /* 获取合法的合成录音名称。 */
#include <time.h> /* 以有界轮询验证异步进程。 */
#include <unistd.h> /* 关闭测试打开的 WAV。 */
#include "screen_archive.h" /* 使用真实归档验证器。 */
#include "screen_playback.h" /* 使用真实 ALSA 播放器。 */
#include "screen_dialogue.h" /* 检查登记样本只回听正确的设备和槽位。 */
#include <sqlite3.h> /* 仅用合成的临时索引模拟已经封存的登记。 */

/* 作用  等待测试播放器切换至期望状态。
 * 输入  播放状态对象及预期状态。
 * 输出  通过断言核对退出状态和子进程回收，无返回值。 */
static void wait_playback(struct screen_playback *playback, enum screen_playback_state state)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000}; /* 模拟事件循环的有限等待。 */
    unsigned int tries; /* 最多等待约三秒。 */

    for (tries = 0; tries < 300 && 0 < playback->pid; tries++) { /* 任务运行时 UI 查询立即返回。 */
        screen_playback_update(playback); /* 使用正式的非阻塞回收路径。 */
        nanosleep(&delay, NULL); /* 让播放进程完成音频搬运。 */
    }
    assert(0 == playback->pid && state == playback->state); /* 防止退出异常被当成播放成功。 */
}

/* 作用  检查归档、登记样本和 SD WAV 的回听流程。
 * 输入  测试根目录及可选的登记或 SD 场景参数。
 * 输出  使用测试 PCM 并核对结果，通过返回 0，断言失败终止。 */
int main(int argc, char **argv)
{
    struct screen_recording items[8]; /* 录音由 shell 测试生成，不读取真实用户音频。 */
    struct screen_recording symlink = {.day = "2026-12-02", .name = "20261202_121003_00001"}; /* 格式正确的符号链接仍然不能播放。 */
    struct screen_playback playback = {0}; /* 开始时没有占用任何声音设备。 */
    size_t count; /* 归档模块检查后的可用记录数。 */
    uint32_t bytes; /* 可播放的单声道 PCM16 字节数。 */
    int fd; /* 只读取已经发布的本地 WAV。 */

    if (argc==3 && !strcmp(argv[2],"enroll")) { /* 模拟刚结束和重启后两种回听场景。 */
        char path[4096]; /* 临时测试目录的 SQLite 路径。 */
        sqlite3 *db=NULL; /* 本用例只接触脚本的临时数据库。 */
        assert(snprintf(path,sizeof(path),"%s/.voicehub/index.sqlite",argv[1])<(int)sizeof(path)); /* 防止路径截断。 */
        assert(sqlite3_open(path,&db)==SQLITE_OK); /* 创建一次性的合成状态。 */
        assert(sqlite3_exec(db,"CREATE TABLE enrollment(id,dir,device,slot,person,result,state);CREATE TABLE slots(device,slot,enroll);INSERT INTO enrollment VALUES(10,'./.voicehub/enroll-a1B2c3','eye',4,1,0,'active');INSERT INTO slots VALUES('eye',4,10)",NULL,NULL,NULL)==SQLITE_OK); /* 登记号与人物号分别测试。 */
        sqlite3_close(db); /* 屏幕应使用自己的只读连接。 */
        fd=screen_enroll_wav(argv[1],"eye",4,1,10,&bytes); /* 刚结束的请求。 */
        assert(fd>=0 && bytes==1280); /* 已取得正式 WAV。 */
        close(fd); /* 下面重新模拟面板重启。 */
        assert(screen_enroll_wav(argv[1],"other",4,1,10,&bytes)<0); /* 不会回听其他设备的人物。 */
        assert(screen_enroll_wav(argv[1],"eye",3,1,10,&bytes)<0); /* 不跨槽误播。 */
        fd=screen_enroll_wav(argv[1],"eye",4,0,0,&bytes); /* 重启后凭当前槽找出原样本。 */
        assert(fd>=0 && !screen_playback_fd(&playback,fd,bytes,"test_interval",20,35)); /* 实际输出落到文件回环。 */
        wait_playback(&playback,SCREEN_PLAYBACK_IDLE); /* 下游逐字节比对。 */
        return 0; /* 这次测试没有使用扬声器。 */
    }
    if (argc==3 && !strcmp(argv[2],"sd")) { /* 独立核对有扩展块的补传 WAV。 */
        assert(!screen_archive_read(argv[1],items,8,&count) && count==1); /* 只有一条正式 SD 录音。 */
        assert(!strcmp(items[0].day,"SD") && items[0].duration_ms==40); /* 元数据不算播放时长。 */
        assert(!screen_playback_range(&playback,argv[1],&items[0],"test_interval",20,35)); /* 必须从真实 PCM 起点加偏移。 */
        wait_playback(&playback,SCREEN_PLAYBACK_IDLE); /* 文件声卡回环供脚本比对。 */
        return 0; /* 全程静音。 */
    }
    assert(2 == argc); /* 需要临时合成归档目录。 */
    assert(0 == screen_archive_read(argv[1], items, 8, &count) && 7 == count); /* 六条正常 WAV 加一条已验证的恢复前缀。 */
    assert(!strcmp(items[0].day, "2026-12-02") && !strcmp(items[0].name, "20261202_121000_00006")); /* 目录与降序记录均正确。 */
    assert(!items[0].recovered && items[6].recovered); /* 正常文件优先，只有恢复文件时显示恢复标记。 */
    fd = screen_archive_open(argv[1], &items[0], &bytes); /* 播放前重新检查实际文件。 */
    assert(0 <= fd && 640 == bytes && 0 == close(fd)); /* 确认头部长度和状态。 */
    assert(0 > screen_archive_open(argv[1], &symlink, &bytes)); /* 拒绝在选择时读取符号链接。 */
    fd = screen_archive_open(argv[1], &items[6], &bytes); /* 确认播放使用列表中的恢复 WAV。 */
    assert(0 <= fd && 640 == bytes && 0 == close(fd)); /* 恢复前缀采用与原 WAV 相同的校验。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[0], "null")); /* ALSA 的 null 插件不需要扬声器。 */
    assert(0 > screen_playback_start(&playback, argv[1], &items[0], "null")); /* 未回收前不会开启第二个任务。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* 播放完整时回到空闲态。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[1], "test_stereo")); /* 把两块不同电平的 WAV 实际写入测试用 PCM 文件。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* shell 将核对左右声道、时长及跨块插值。 */
    assert(screen_playback_range(&playback,argv[1],&items[1],"null",19,41)<0); /* 拒绝超出 40 毫秒录音的区间。 */
    assert(screen_playback_range(&playback,argv[1],&items[1],"null",30,25)<0); /* 拒绝反向边界。 */
    assert(!screen_playback_range(&playback,argv[1],&items[1],"test_interval",20,35)); /* 截取第二个电平的十五毫秒。 */
    wait_playback(&playback,SCREEN_PLAYBACK_IDLE); /* 由下面的文件回环逐样本核对。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[1], "test_mono")); /* 模拟只接收一声道的原始设备，验证回退。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* shell 将比较单声道输出与原 WAV 的全部采样。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[0], "smartglass_nonexistent_device")); /* 错误设备也异步打开。 */
    wait_playback(&playback, SCREEN_PLAYBACK_ERROR); /* ALSA 失败应改变界面状态。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[0], "null")); /* 重新启动测试播放器。 */
    screen_playback_stop(&playback); /* 即使启动瞬间停止也不得遗失。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* 取消后资源回收。 */
    screen_playback_close(&playback); /* 最终清理可在空闲态重复调用。 */
    puts("PASS: panel archive WAV, ALSA null playback, failure and cancellation"); /* 提供 CI 可见的结果。 */
    return 0; /* 所有本地播放检查通过。 */
}
