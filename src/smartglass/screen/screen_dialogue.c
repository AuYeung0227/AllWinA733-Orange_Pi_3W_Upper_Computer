#include "screen_dialogue.h" /* 读自己的离线语音结果文件。 */
#include <json-c/json.h> /* 对 JSON 字符串、数字和转义按标准解析。 */
#include <sqlite3.h> /* 界面使用只读连接，后台负责写入。 */
#include <limits.h> /* 验证结果和数据库路径。 */
#include <fcntl.h> /* 按已核验的私有目录逐级读取登记原音。 */
#include <unistd.h> /* 回收临时打开的目录。 */
#include <stdio.h> /* 格式化匿名和本地人物显示名。 */
#include <stdlib.h> /* 分配和释放分页文字。 */
#include <string.h> /* 安全复制中文显示内容。 */
#include <sys/stat.h> /* 限制可加载的结果文件大小。 */

/* 作用  释放已载入的对话页。
 * 输入  要关闭的对话结构。
 * 输出  释放行数据并清空状态，无返回值。 */
void screen_dialogue_close(struct screen_dialogue *d)
{
    free(d->rows); /* 释放当前详情页持有的文本。 */
    memset(d,0,sizeof(*d)); /* 避免翻页或重新进入时使用旧索引。 */
}

/* 作用  以只读方式打开声纹与分析索引。
 * 输入  录音根路径。
 * 输出  成功返回 SQLite 连接，由调用者关闭，失败返回 NULL。 */
static sqlite3 *open_index(const char *root)
{
    char path[PATH_MAX]; /* 私有语音资料目录。 */
    sqlite3 *db=NULL; /* SQLite 可能在启动失败时分配错误对象。 */
    if (snprintf(path,sizeof(path),"%s/.voicehub/index.sqlite",root)>=(int)sizeof(path)) return NULL; /* 不允许路径截短。 */
    if (sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)!=SQLITE_OK) { /* 旧录音仍可进入播放。 */
        sqlite3_close(db); /* 兼容空指针。 */
        return NULL; /* 后台尚未初始化。 */
    }
    sqlite3_busy_timeout(db,100); /* 短事务期间最多等待一百毫秒。 */
    return db; /* 调用者持有只读连接。 */
}

/* 作用  查找指定眼镜槽位及登记请求的可回听样本。
 * 输入  录音根、设备、槽位、人物编号、请求号及长度输出地址。
 * 输出  成功返回已定位的 WAV 描述符并填写字节数，由调用者关闭，失败返回 -1。 */
int screen_enroll_wav(const char *root,const char *device,int slot,int person,long long request,uint32_t *bytes)
{
    sqlite3 *db=open_index(root); /* 回听不修改库，也不需要连接眼镜。 */
    sqlite3_stmt *q=NULL; /* 同一次登记优先，否则使用该槽最近正式保存的登记。 */
    int root_fd=-1,bank=-1,session=-1,fd=-1; /* 目录逐级打开，最终已验证 WAV 归调用者。 */
    const char *sql="SELECT e.dir FROM enrollment e WHERE e.device=? AND e.slot=? AND (?=0 OR e.person=?) AND e.result=0 AND e.state IN ('sample','active','quality') AND (e.id=? OR e.id IN (SELECT enroll FROM slots WHERE device=e.device AND slot=e.slot)) ORDER BY (e.id=?) DESC LIMIT 1"; /* 每项选择均绑定参数。 */
    if (!db || !device || sqlite3_prepare_v2(db,sql,-1,&q,NULL)!=SQLITE_OK) goto out; /* 没有可打开的登记。 */
    sqlite3_bind_text(q,1,device,-1,SQLITE_TRANSIENT); /* 同一副眼镜的槽位。 */
    sqlite3_bind_int(q,2,slot); /* 使用当前屏幕选中的槽。 */
    sqlite3_bind_int(q,3,person); /* 新建人物时可听选中槽已保存的样本。 */
    sqlite3_bind_int(q,4,person); /* 复录时只选择对应人物。 */
    sqlite3_bind_int64(q,5,request); /* 刚完成的会话无需等待新的模板。 */
    sqlite3_bind_int64(q,6,request); /* 当前会话排第一。 */
    if (sqlite3_step(q)!=SQLITE_ROW) goto out; /* 明确失败的登记没有可回听文件。 */
    const char *path=(const char *)sqlite3_column_text(q,0); /* 旧数据中路径可能是绝对或相对的。 */
    const char *name=path?strrchr(path,'/'):NULL; /* 仅接受本程序 mkdtemp 产生的目录名。 */
    if (!name || strncmp(++name,"enroll-",7) || strlen(name)!=13) goto out; /* 禁止从其他位置挑选文件。 */
    root_fd=open(root,O_RDONLY|O_DIRECTORY|O_CLOEXEC); /* 用户指定的录音根。 */
    if (root_fd<0) goto out; /* 根目录不可用。 */
    bank=openat(root_fd,".voicehub",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC); /* 禁止将私有目录重定向。 */
    if (bank<0) goto out; /* 尚无登记资料。 */
    session=openat(bank,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC); /* 重启后也用这个已发布会话。 */
    if (session>=0) fd=screen_archive_wav_in(session,0,bytes); /* 与正常录音采用同样的 PCM 与长度检查。 */
out:
    if (session>=0) close(session); /* 打开的 WAV 独立于会话目录。 */
    if (bank>=0) close(bank); /* 回收私有库目录。 */
    if (root_fd>=0) close(root_fd); /* 不再访问根目录。 */
    sqlite3_finalize(q); /* 归还读语句。 */
    sqlite3_close(db); /* 避免长期锁住录音库。 */
    return fd; /* 播放端接管这个文件。 */
}

/* 作用  查询登记请求的屏幕状态文字。
 * 输入  录音根、请求号、文字缓冲区及容量。
 * 输出  找到可显示状态时写入文字并返回 1，否则返回 0。 */
int screen_enroll_state(const char *root,long long request,char *text,size_t capacity)
{
    sqlite3 *db=open_index(root); /* 只读观察当前请求。 */
    sqlite3_stmt *q=NULL; /* 查询具体人物编号和提取结果。 */
    int ok=0; /* 暂时不可读时保留界面已有状态。 */
    if (!db) return 0; /* 仍可通过进程事件观察采集。 */
    if (sqlite3_prepare_v2(db,"SELECT state,person FROM enrollment WHERE id=?",-1,&q,NULL)==SQLITE_OK) { /* 避免误用另一场登记。 */
        sqlite3_bind_int64(q,1,request); /* 只读匹配本地请求号的状态。 */
        if (sqlite3_step(q)==SQLITE_ROW) { /* 终态可能在采集进程结束后变化。 */
            const char *state=(const char *)sqlite3_column_text(q,0); /* SQLite 文字在 finalize 前有效。 */
            const char *label=!strcmp(state,"active")?"双端登记成功":!strcmp(state,"sample")?"眼镜与样本已保存，等待提取":!strcmp(state,"quality")?"单人有效语音不足，请重录":!strcmp(state,"uncertain")?"眼镜结果待核对":NULL; /* 区分硬件与模型结果。 */
            if (label) { /* 待定及明确失败由采集进程显示原因。 */
                snprintf(text,capacity,"人物 %04d · %s",sqlite3_column_int(q,1),label); /* 供屏幕显示本机编号。 */
                ok=1; /* 成功取得该请求的状态。 */
            }
        }
    }
    sqlite3_finalize(q); /* 释放语句。 */
    sqlite3_close(db); /* 避免界面长时间阻塞后台写入。 */
    return ok; /* 未知时保持原反馈。 */
}

/* 作用  解析分析文件并校验各句的播放区间。
 * 输入  对话结构、结果路径及录音时长（毫秒）。
 * 输出  将对话行写入结构，成功返回 0，读取或校验失败返回 -1。 */
static int read_lines(struct screen_dialogue *d,const char *path,uint32_t duration)
{
    struct stat st; /* 限制 JSON 占用的内存。 */
    if (lstat(path,&st) || !S_ISREG(st.st_mode) || st.st_size>8*1024*1024) return -1; /* 不读取软链接或异常大文件。 */
    json_object *doc=json_object_from_file(path),*segments=NULL; /* 当前详情页的临时 JSON 对象。 */
    int rc=-1; /* 所有字段通过才展示结果。 */
    size_t capacity=0; /* 逐步增长，避免每一行重新分配。 */
    if (!doc || !json_object_object_get_ex(doc,"segments",&segments) || !json_object_is_type(segments,json_type_array)) goto done; /* 必须是本项目的数组结果。 */
    for (size_t i=0;i<json_object_array_length(segments);i++) { /* 按原时间顺序排列。 */
        json_object *row=json_object_array_get_idx(segments,i),*a=NULL,*b=NULL,*v=NULL,*pid=NULL,*name=NULL,*ol=NULL; /* 每条的必选和可选字段。 */
        if (!json_object_object_get_ex(row,"start_ms",&a) || !json_object_object_get_ex(row,"end_ms",&b) || !json_object_object_get_ex(row,"text",&v) || !json_object_is_type(v,json_type_string)) goto done; /* 拒绝缺少边界的回听操作。 */
        int64_t begin=json_object_get_int64(a),end=json_object_get_int64(b); /* 先用大整数验证后转换为毫秒。 */
        if (begin<0 || end<=begin || end>duration) goto done; /* 绝不播放录音窗口以外的数据。 */
        json_object_object_get_ex(row,"person_id",&pid); /* 早期匿名格式也能读取。 */
        json_object_object_get_ex(row,"display_name",&name); /* 名字可为空。 */
        json_object_object_get_ex(row,"overlap",&ol); /* 明确标志多人同时发言。 */
        const char *speaker=name?json_object_get_string(name):NULL,*p=json_object_get_string(v); /* 获取 UTF-8 原文。 */
        char label[112]; /* 不把最相似者强行当作实名。 */
        if (ol && json_object_get_boolean(ol)) strcpy(label,"重叠"); /* 保留重叠。 */
        else if (pid && json_object_get_int(pid)>0) { /* 已通过人物库门限。 */
            if (speaker && *speaker) snprintf(label,sizeof(label),"%s",speaker); /* 使用登记人的显示名快照。 */
            else snprintf(label,sizeof(label),"人物 %04d",json_object_get_int(pid)); /* 未命名时用稳定编号。 */
        } else strcpy(label,"未知"); /* 门限不足，保留未知。 */
        do { /* 按 Unicode 字符边界折行，所有文字都可以翻页查看。 */
            size_t bytes=0,chars=0; /* 限制单行宽度。 */
            while (p[bytes] && chars<38) { /* 每行最多 38 个中文字符。 */
                bytes++; /* 至少消耗首字节。 */
                while (((unsigned char)p[bytes]&0xc0)==0x80) bytes++; /* 不截断 UTF-8 续字节。 */
                chars++; /* 完成一个字符。 */
            }
            if (bytes>=sizeof(d->rows[0].text) || d->count>=20000) goto done; /* 拒绝越界或异常结果。 */
            if (d->count==capacity) { /* 以倍增方式分配当前录音的行。 */
                capacity=capacity?capacity*2:16; /* 空白文件不预分配大页。 */
                struct screen_line *more=realloc(d->rows,capacity*sizeof(*more)); /* 保持已有数据。 */
                if (!more) goto done; /* 本轮加载失败。 */
                d->rows=more; /* 更新可用缓冲。 */
            }
            struct screen_line *line=&d->rows[d->count++]; /* 增加一条可触摸显示行。 */
            line->start_ms=(uint32_t)begin; /* 折行仍回听完整原句。 */
            line->end_ms=(uint32_t)end; /* 结束处不得延伸到下一句。 */
            snprintf(line->who,sizeof(line->who),"%s",label); /* 保存可独立显示的人物。 */
            memcpy(line->text,p,bytes); /* 复制当前行文字。 */
            line->text[bytes]=0; /* 明确结束字符串。 */
            p+=bytes; /* 后续字符下一行继续。 */
        } while (*p); /* 空文本也保留时间段。 */
    }
    rc=0; /* 全部可显示句子已就绪。 */
done:
    if (doc) json_object_put(doc); /* 释放解析树，仅保留轻量 UI 文本。 */
    if (rc) screen_dialogue_close(d); /* 不显示部分损坏结果。 */
    return rc; /* 调用者可显示失败原因。 */
}

/* 作用  为当前录音加载对话详情。
 * 输入  对话结构、录音根和所选条目。
 * 输出  在结构中填入页面状态或对话行，成功返回 0，错误返回 -1。 */
int screen_dialogue_load(struct screen_dialogue *d,const char *root,const struct screen_recording *item)
{
    sqlite3 *db=open_index(root); /* 不创建文件。 */
    sqlite3_stmt *q=NULL; /* 查询该文件最后一版分析结果。 */
    char rel[96],path[PATH_MAX]; /* 只从已通过目录校验的录音定位结果。 */
    long long id=0; /* 已发布结果的任务号。 */
    screen_dialogue_close(d); /* 清理上次打开的录音。 */
    strcpy(d->status,item->recovered?"恢复片段，可回听原音":"等待后台入队"); /* 旧资料尚在扫描时仍可进入。 */
    if (!db) return 0; /* 后台尚未建立索引。 */
    if (!strcmp(item->day,"SD")) snprintf(rel,sizeof(rel),"SD/%s",item->name); /* 与后台扫描卡内文件的路径一致。 */
    else snprintf(rel,sizeof(rel),"%s/%s/audio.wav",item->day,item->name); /* 与后台 sources 表同一相对路径。 */
    if (!item->recovered && sqlite3_prepare_v2(db,"SELECT j.id,j.state FROM sources s JOIN jobs j ON s.sha=j.sha WHERE s.path=? ORDER BY j.id DESC LIMIT 1",-1,&q,NULL)==SQLITE_OK) { /* 等待、运行、失败均可显示。 */
        sqlite3_bind_text(q,1,rel,-1,SQLITE_TRANSIENT); /* 绑定选择的录音。 */
        if (sqlite3_step(q)==SQLITE_ROW) { /* 后台已接收该资料。 */
            const char *state=(const char *)sqlite3_column_text(q,1); /* 读状态再释放语句。 */
            if (!strcmp(state,"done")) id=sqlite3_column_int64(q,0); /* 只有已发布结果才打开 JSON。 */
            const char *label=id?"点击一句可回听":!strcmp(state,"running")?"正在识别人声和文字":!strcmp(state,"failed")?"分析失败，可在后台重试":!strcmp(state,"retry")?"分析稍后重试":"已排队"; /* 面板反馈。 */
            snprintf(d->status,sizeof(d->status),"%s",label); /* 保存人可读的状态。 */
        }
    }
    sqlite3_finalize(q); /* 结束数据库读取。 */
    sqlite3_close(db); /* 不占用后台写锁。 */
    if (!id) return 0; /* 无已完成结果。 */
    if (snprintf(path,sizeof(path),"%s/.voicehub/job-%lld.json",root,id)>=(int)sizeof(path) || read_lines(d,path,item->duration_ms)) { /* 核验时间与文件。 */
        strcpy(d->status,"对话结果读取失败"); /* 可以返回列表重试。 */
        return -1; /* 提供诊断。 */
    }
    if (!d->count) strcpy(d->status,"未检测到有效语音"); /* 静音是正常的完整分析。 */
    return 0; /* 详情可显示。 */
}
