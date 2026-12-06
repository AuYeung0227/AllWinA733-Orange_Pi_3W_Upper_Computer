#include "dialogue.h" /* 只在原始录音时间轴上组合模型结果。 */
#include <errno.h> /* 区分容量和取消错误。 */
#include <stdlib.h> /* 动态分配实际的片段数。 */
#include <string.h> /* 拼接同一匿名说话人的清晰语音。 */

/* 作用  结合语音区间和说话人边界切分对话。
 * 输入  speech、turns 两组区间及各自数量，结果数组与数量的接收地址。
 * 输出  成功返回 0，out 和 count 给出分句及数量，数组由调用者释放。失败返回 -1。 */
int dialogue_lines(const struct analysis_span *speech,size_t ns,const struct analysis_turn *turns,size_t nt,
                   struct dialogue_line **out,size_t *count)
{
    size_t cap=ns+2*nt+1,used=0; /* 每个说话人区间贡献至多两个切分点。 */
    struct dialogue_line *rows=calloc(cap,sizeof(*rows)); /* 只为本段音频保留时间信息。 */
    if (!rows) return -1; /* 告知上层本次内存不足。 */
    for (size_t s=0;s<ns;s++) { /* VAD 已按时间排序，间隔静音不产生文字。 */
        size_t first=used; /* 相邻 VAD 段不能跨越长停顿合并。 */
        for (int pos=speech[s].begin;pos<speech[s].end;) { /* 每个边界保证时间向前。 */
            int end=speech[s].end,id=-1; /* 默认没有足够的说话人证据。 */
            for (size_t t=0;t<nt;t++) { /* 逐一考虑开始、结束及重叠的区间。 */
                int begin=turns[t].time.begin,last=turns[t].time.end; /* 与当前短句共用采样单位。 */
                if (begin>pos && begin<end) end=begin; /* 下一个新说话人的起点。 */
                if (last>pos && last<end) end=last; /* 现有声源的结束也可能改变归属。 */
                if (begin<=pos && pos<last) { /* 该声源在当前位置活跃。 */
                    if (id==-1) id=turns[t].speaker; /* 第一个活跃声源。 */
                    else if (id!=turns[t].speaker) id=-2; /* 两个不同声源同在时保留重叠。 */
                }
            }
            if (used>first && rows[used-1].speaker==id) rows[used-1].time.end=end; /* 忽略不改变归属的边界。 */
            else { /* 创建可单独回听的一行。 */
                if (used>=cap) { /* 模型异常时不可越界写。 */
                    free(rows); /* 尚未移交给调用者。 */
                    errno=EOVERFLOW; /* 标记时间轴超出预计。 */
                    return -1; /* 让后台保留重试机会。 */
                }
                rows[used++]=(struct dialogue_line){{pos,end},id}; /* 保存同一窗口的标签与时间。 */
            }
            pos=end; /* 正好从上段终点继续。 */
        }
    }
    *out=rows; /* 调用者在发布或失败后释放。 */
    *count=used; /* 只遍历实际记录。 */
    return 0; /* 空结果同样可用。 */
}

/* 作用  为本段录音中的匿名说话人匹配已登记人物。
 * 输入  浮点录音、分句数组及数量、身份表和中断标志。
 * 输出  更新各簇的 ids，正常处理或跳过比对返回 0，失败返回 -1。 */
int dialogue_people(const float *audio,const struct dialogue_line *lines,size_t count,
                    struct voice_identity ids[ANALYSIS_MAX_SPEAKERS],const volatile sig_atomic_t *stop)
{
    const char *root=getenv("SMARTGLASS_RECORD_DIR"),*model=getenv("SMARTGLASS_SPEAKER_MODEL"); /* 命令行和后台可共享配置。 */
    struct voice_store store; /* 仅在配置了人物库时读取。 */
    char tag[65]; /* 当前部署权重的指纹。 */
    float *buffer=NULL; /* 重用一个 3.2 秒窗口。 */
    struct voice_embed *encoder=NULL; /* 延迟加载，在首次有效人声时使用。 */
    int rc=-1; /* 包含模型或数据库故障时不发布。 */
    if (!root && !model) return 0; /* 兼容原分析器的匿名使用方式。 */
    if (!root || !model || voice_digest(model,tag) || voice_store_open(&store,root)) return -1; /* 不用其他模型的向量。 */
    sqlite3_stmt *q=NULL; /* 空库时无需启动声纹模型。 */
    if (voice_prepare(store.db,&q,"SELECT 1 FROM voices WHERE model=? LIMIT 1")) goto done; /* 确认模型有可比对象。 */
    sqlite3_bind_text(q,1,tag,-1,SQLITE_TRANSIENT); /* 检查同一套权重。 */
    int step=sqlite3_step(q); /* 仅查看第一条匹配。 */
    sqlite3_finalize(q); /* 模型运行期间不持有查询。 */
    if (step==SQLITE_DONE) { /* 所有人目前均为未知。 */
        rc=0; /* 正常分析文字及分人。 */
        goto done; /* 节约内存和时间。 */
    }
    if (step!=SQLITE_ROW) goto done; /* 数据库不可用。 */
    buffer=malloc(VOICE_WINDOW*sizeof(*buffer)); /* 一个语音窗约 200 KiB。 */
    encoder=voice_embed_open(model); /* 前一个分段模型已经释放。 */
    if (!buffer || !encoder) goto done; /* 拒绝不完整初始化。 */
    for (int speaker=0;speaker<ANALYSIS_MAX_SPEAKERS && !*stop;speaker++) { /* 对文件内每个声源独立聚合。 */
        size_t used=0; /* 当前窗中已有的有效采样数。 */
        int windows=0; /* 每人最多取三窗，约 9.6 秒。 */
        float sum[VOICE_DIM]={0},v[VOICE_DIM]; /* 全部窗口共用当前人物的累加器。 */
        for (size_t i=0;i<count && windows<3;i++) { /* 按顺序选单人在说的区间。 */
            if (lines[i].speaker!=speaker) continue; /* 重叠和未知不会用作身份依据。 */
            for (int pos=lines[i].time.begin;pos<lines[i].time.end && windows<3;) { /* 允许短句拼成一窗。 */
                size_t n=(size_t)(lines[i].time.end-pos); /* 有效区间剩余大小。 */
                if (n>VOICE_WINDOW-used) n=VOICE_WINDOW-used; /* 不写出缓冲边界。 */
                memcpy(buffer+used,audio+pos,n*sizeof(*buffer)); /* 始终引用原录音采样。 */
                used+=n; /* 记录已积累音频。 */
                pos+=(int)n; /* 移至下一个待采样点。 */
                if (used<VOICE_WINDOW) continue; /* 继续合并同一声源的区间。 */
                if (voice_embed_run(encoder,buffer,used,v)) goto done; /* 本窗执行真实推理。 */
                for (int j=0;j<VOICE_DIM;j++) sum[j]+=v[j]; /* 多窗等权累计。 */
                windows++; /* 已完成的一窗。 */
                used=0; /* 准备下一窗。 */
            }
        }
        if (!windows && used>=ANALYSIS_RATE) { /* 至少一秒的短声源可零填充后匹配。 */
            if (voice_embed_run(encoder,buffer,used,sum)) goto done; /* 提取一次短窗。 */
            windows=1; /* 可执行开放集门限。 */
        }
        if (windows && (voice_average(sum) || voice_gallery_match(&store,tag,sum,&ids[speaker]))) goto done; /* 身份不足时保留零号。 */
    }
    rc=*stop?-1:0; /* 取消时禁止发布部分身份。 */
done:
    voice_embed_close(encoder); /* 加载转写模型前释放本模型。 */
    free(buffer); /* 回收语音窗。 */
    voice_store_close(&store); /* 回收本机文件索引。 */
    return rc; /* 告知是否可继续生成文字。 */
}
