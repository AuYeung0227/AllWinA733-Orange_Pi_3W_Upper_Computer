#include "voice_gallery.h" /* 登记提取和开放集比对。 */
#include <errno.h> /* 区分文件、数值和质量错误。 */
#include <math.h> /* 向量归一化与相似度。 */
#include <openssl/evp.h> /* 使用系统 SHA-256 校验权重。 */
#include <fcntl.h> /* 拒绝登记文件的符号链接。 */
#include <stdlib.h> /* 回收音频样本。 */
#include <string.h> /* 复制人物显示名。 */
#include <unistd.h> /* 关闭文件描述符。 */

/* 作用  计算模型文件的 SHA-256 版本标识。
 * 输入  模型路径及至少 65 字节的输出数组。
 * 输出  成功写入十六进制摘要并返回 0，失败返回 -1。 */
int voice_digest(const char *path,char hex[65])
{
    unsigned char data[8192],digest[EVP_MAX_MD_SIZE]; /* 流式散列控制内存。 */
    unsigned length=0; /* 最后应为三十二字节。 */
    size_t n; /* 本次读取的真实字节数。 */
    int ret=-1; /* 任一读取失败均不关联模型版本。 */
    FILE *f=fopen(path,"rb"); /* 仅读本地模型。 */
    if (!f) return -1; /* 权重尚未部署。 */
    EVP_MD_CTX *ctx=EVP_MD_CTX_new(); /* 此次校验独享状态。 */
    if (!ctx || !EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)) goto done; /* 正确选择 SHA-256。 */
    while ((n=fread(data,1,sizeof(data),f))!=0) { /* 无需整文件载入。 */
        if (!EVP_DigestUpdate(ctx,data,n)) goto done; /* 终止不完整的散列。 */
    }
    if (ferror(f) || !EVP_DigestFinal_ex(ctx,digest,&length) || length!=32) goto done; /* 避免把短读当作模型。 */
    for (unsigned i=0;i<length;i++) snprintf(hex+2*i,3,"%02x",digest[i]); /* 使用可移植的十六进制主键。 */
    ret=0; /* 版本键可用。 */
done:
    EVP_MD_CTX_free(ctx); /* 释放散列上下文。 */
    fclose(f); /* 回收模型文件。 */
    return ret; /* 只有完整校验才成功。 */
}

/* 作用  将累积声纹向量归一化。
 * 输入  待原地处理的固定维度向量。
 * 输出  成功写回单位向量返回 0，无法归一化返回 -1。 */
int voice_average(float sum[VOICE_DIM])
{
    double norm=0; /* 双精度累加平方和。 */
    for (int i=0;i<VOICE_DIM;i++) norm+=(double)sum[i]*sum[i]; /* 计算欧氏范数。 */
    if (!isfinite(norm) || norm<1e-12) return -1; /* 无声或退化向量不能入库。 */
    norm=sqrt(norm); /* 除以模长后内积即余弦。 */
    for (int i=0;i<VOICE_DIM;i++) sum[i]=(float)(sum[i]/norm); /* 原地归一化。 */
    return 0; /* 产生一个单位向量。 */
}

/* 作用  在当前模型版本的有效模板中匹配人物。
 * 输入  声纹库、模型标识、待比对向量和身份输出结构。
 * 输出  成功填写判定和分数并返回 0，访问失败返回 -1。 */
int voice_gallery_match(struct voice_store *s,const char *tag,const float vector[VOICE_DIM],struct voice_identity *out)
{
    sqlite3_stmt *q=NULL; /* 已登记人物可以有多段样本，选择每人最好的得分。 */
    int person=0,rc; /* 当前最佳人物与查询结果。 */
    double best=-2,second=-2; /* 两个不同人物的最高分。 */
    memset(out,0,sizeof(*out)); /* 默认保留未知。 */
    if (voice_prepare(s->db,&q,"SELECT e.person,p.name,v.vector FROM voices v JOIN enrollment e ON e.id=v.enroll JOIN people p ON p.id=e.person WHERE v.model=? AND e.state='active' ORDER BY e.person")) return -1; /* 只比较同一模型产生的向量。 */
    sqlite3_bind_text(q,1,tag,-1,SQLITE_TRANSIENT); /* 模型文件变化即隔离旧模板。 */
    while ((rc=sqlite3_step(q))==SQLITE_ROW) { /* 人物数量小，不需要额外向量索引。 */
        float saved[VOICE_DIM]; /* 先复制以保证地址对齐。 */
        double score=0; /* 当前模板的余弦相似度。 */
        int id=sqlite3_column_int(q,0); /* 编号独立于眼镜槽位。 */
        if (sqlite3_column_bytes(q,2)!=(int)sizeof(saved)) continue; /* 跳过损坏的模板。 */
        memcpy(saved,sqlite3_column_blob(q,2),sizeof(saved)); /* SQLite 释放语句后指针失效。 */
        for (int i=0;i<VOICE_DIM;i++) score+=(double)saved[i]*vector[i]; /* 单位向量点积。 */
        if (!isfinite(score)) continue; /* 非法数不能胜出。 */
        if (score>best) { /* 更新最高分并保留不同人物的竞争分数。 */
            if (person!=id) second=best; /* 同一人的复录不互相竞争。 */
            best=score; /* 保存最高余弦。 */
            person=id; /* 记住对应的稳定编号。 */
            const unsigned char *name=sqlite3_column_text(q,1); /* 新人物允许暂未命名。 */
            snprintf(out->name,sizeof(out->name),"%s",name?(const char *)name:""); /* 保存本次显示名。 */
        } else if (id!=person && score>second) second=score; /* 跟踪不同人物的最近竞争者。 */
    }
    sqlite3_finalize(q); /* 提取结束释放读锁。 */
    if (rc!=SQLITE_DONE) return -1; /* 数据库错误不能伪装成未知人物。 */
    out->score=person?(float)best:0; /* 用于本地比较阈值。 */
    if (person && best>=0.52 && best-second>=0.08) out->person=person; /* 初始保守阈值，需现场留出集复核。 */
    else out->name[0]=0; /* 不向未知说话人带入候选实名。 */
    return 0; /* 未知也是正常结果。 */
}

/* 作用  筛查登记音频并合成单人模板。
 * 输入  编码模型、分段选项、浮点音频和采样数及模板输出缓冲。
 * 输出  合格写入向量并返回 0，质量不足返回 1，推理故障返回 -1。 */
static int quality_vector(const char *model,const struct analysis_options *opt,const float *audio,int32_t n,float *sum)
{
    struct analysis_span spans[ANALYSIS_MAX_SPANS]; /* 只选 Silero 判断为语音的位置。 */
    struct analysis_turn turns[ANALYSIS_MAX_TURNS]; /* 检查是否有另一个持续说话的人。 */
    long durations[ANALYSIS_MAX_SPEAKERS]={0}; /* 统计每个匿名人的实际时长。 */
    volatile sig_atomic_t stop=0; /* 一段登记最多二十秒。 */
    size_t ns=0,nt=0; /* 两个模型的区间数。 */
    int voiced=0,dominant=0,others=0,windows=0,ret=-1; /* 区分质量拒绝和运行时错误。 */
    if (analysis_find_speech(opt,audio,n,spans,&ns,&stop)) return -1; /* VAD 故障可以重试。 */
    for (size_t i=0;i<ns;i++) voiced+=spans[i].end-spans[i].begin; /* 统计真实有效语音。 */
    if (voiced<10*ANALYSIS_RATE) return 1; /* 不足十秒时需要重录。 */
    if (analysis_find_turns(opt,audio,n,turns,&nt,&stop)) return -1; /* 使用独立分段排查持续混说。 */
    for (size_t i=0;i<nt;i++) durations[turns[i].speaker]+=turns[i].time.end-turns[i].time.begin; /* 汇总各人活动区间。 */
    for (int j=0;j<ANALYSIS_MAX_SPEAKERS;j++) { /* 允许很短的分段抖动。 */
        if (durations[j]>dominant) { /* 新的主讲人出现。 */
            others+=dominant; /* 把原主讲时长转入其他人。 */
            dominant=(int)durations[j]; /* 保存最长时长。 */
        } else others+=(int)durations[j]; /* 其余匿名声源的累计时长。 */
    }
    if (dominant<8*ANALYSIS_RATE || others>ANALYSIS_RATE) return 1; /* 不以多人的混音建立模板。 */
    struct voice_embed *encoder=voice_embed_open(model); /* 释放分段模型后再加载声纹模型。 */
    if (!encoder) return -1; /* 权重或运行库故障。 */
    float buffer[VOICE_WINDOW],v[VOICE_DIM],used_sum[VOICE_DIM]={0}; /* 每次只积累一个语音窗口。 */
    size_t used=0; /* 拼接有效语音，排除长静音。 */
    for (size_t i=0;i<ns;i++) { /* 顺序读取有效语音位置。 */
        for (int32_t pos=spans[i].begin;pos<spans[i].end;) { /* 长段拆成固定窗。 */
            size_t count=(size_t)(spans[i].end-pos); /* 本段还可以使用的样本。 */
            if (count>VOICE_WINDOW-used) count=VOICE_WINDOW-used; /* 限制拷贝范围。 */
            memcpy(buffer+used,audio+pos,count*sizeof(float)); /* 组合同一登记中的语音。 */
            pos+=(int32_t)count; /* 前进已处理的位置。 */
            used+=count; /* 更新固定窗内占用。 */
            if (used!=VOICE_WINDOW) continue; /* 从之后的小段补足。 */
            if (voice_embed_run(encoder,buffer,used,v)) goto done; /* 实际在板端做推理。 */
            for (int j=0;j<VOICE_DIM;j++) used_sum[j]+=v[j]; /* 对多窗等权累计。 */
            windows++; /* 记录有效窗数。 */
            used=0; /* 开始下一个不重叠的窗口。 */
        }
    }
    if (windows<3) ret=1; /* 至少三段独立的 3.2 秒声纹证据。 */
    else if (!voice_average(used_sum)) { /* 平均模板需要重新归一化。 */
        memcpy(sum,used_sum,sizeof(used_sum)); /* 移交给数据库写入阶段。 */
        ret=0; /* 样本质量及推理均通过。 */
    }
done:
    voice_embed_close(encoder); /* 向量入库之前释放大模型。 */
    return ret; /* 一表示需要重新录音。 */
}

/* 作用  处理一条待建模登记并把结果写入人物库。
 * 输入  声纹库、模型路径、版本标识及分析选项。
 * 输出  处理一条合格或质量拒绝记录返回 1，空闲返回 0，执行失败返回 -1。 */
int voice_gallery_extract(struct voice_store *s,const char *model,const char *tag,const struct analysis_options *options)
{
    sqlite3_stmt *q=NULL; /* 先选任务，模型运行期间不持有事务。 */
    char wav[PATH_MAX]; /* 完整登记目录中的最终文件。 */
    sqlite3_int64 id; /* 一个登记会话只发布一份同版本模板。 */
    int fd,rc,quality,ret=-1; /* 记录质量、执行和写库结果。 */
    float *audio=NULL,v[VOICE_DIM]; /* WAV 解码数据与最终向量。 */
    int32_t n=0; /* 音频样本数。 */
    if (voice_prepare(s->db,&q,"SELECT e.id,e.dir FROM enrollment e WHERE e.state IN ('sample','active') AND NOT EXISTS(SELECT 1 FROM voices v WHERE v.enroll=e.id AND v.model=?) AND NOT EXISTS(SELECT 1 FROM rejected r WHERE r.enroll=e.id AND r.model=?) ORDER BY e.id LIMIT 1")) return -1; /* 权重升级后可从原声重建。 */
    sqlite3_bind_text(q,1,tag,-1,SQLITE_TRANSIENT); /* 查找需要此版本的登记。 */
    sqlite3_bind_text(q,2,tag,-1,SQLITE_TRANSIENT); /* 已知质量拒绝不循环占用推理资源。 */
    rc=sqlite3_step(q); /* 决定本轮有无待处理登记。 */
    if (rc!=SQLITE_ROW) { /* 没有新任务或读取失败。 */
        sqlite3_finalize(q); /* 立即释放查询。 */
        return rc==SQLITE_DONE?0:-1; /* 零表示空闲。 */
    }
    id=sqlite3_column_int64(q,0); /* 锁定本次输入标识。 */
    rc=snprintf(wav,sizeof(wav),"%s/audio.wav",sqlite3_column_text(q,1)); /* 只使用已完整发布的 WAV。 */
    sqlite3_finalize(q); /* 推理不持有数据库锁。 */
    if (rc<0 || rc>=(int)sizeof(wav)) return -1; /* 防止路径截断。 */
    fd=open(wav,O_RDONLY|O_NOFOLLOW|O_CLOEXEC); /* 不跟随替换的音频符号链接。 */
    if (fd<0) return -1; /* 留给后续恢复。 */
    FILE *source=fdopen(fd,"rb"); /* 共用已有的 WAV 验证和读取。 */
    if (!source) { /* 文件流尚未接管句柄。 */
        close(fd); /* 回收打开的音频。 */
        return -1; /* 下次可重试。 */
    }
    rc=analysis_read_wav(source,&audio,&n); /* 根据实际文件头获取 PCM。 */
    fclose(source); /* 始终关闭输入。 */
    if (rc) return -1; /* 损坏的文件不送入模型。 */
    quality=quality_vector(model,options,audio,n,v); /* 先验证单人有效语音，再生成模板。 */
    free(audio); /* 只保留 192 个浮点数。 */
    if (quality<0 || voice_sql(s->db,"BEGIN IMMEDIATE")) return -1; /* 模型故障不会永久拒绝语音。 */
    if (quality) { /* 保存此权重版本的质量决定。 */
        if (voice_prepare(s->db,&q,"INSERT OR IGNORE INTO rejected(enroll,model) VALUES(?,?)")) goto done; /* 标为重录。 */
    } else { /* 合格向量和人员状态必须以事务同时发布。 */
        if (voice_prepare(s->db,&q,"INSERT OR REPLACE INTO voices(enroll,model,vector) VALUES(?,?,?)")) goto done; /* 不写到公开日志。 */
        sqlite3_bind_blob(q,3,v,sizeof(v),SQLITE_TRANSIENT); /* 数据库存储本地私有副本。 */
    }
    sqlite3_bind_int64(q,1,id); /* 绑定本次会话。 */
    sqlite3_bind_text(q,2,tag,-1,SQLITE_TRANSIENT); /* 保留完整模型指纹。 */
    if (voice_done(q)) goto done; /* 不使用半写入的向量。 */
    if (voice_prepare(s->db,&q,quality?"UPDATE enrollment SET state='quality' WHERE id=? AND state='sample'":"UPDATE enrollment SET state='active' WHERE id=? AND state IN ('active','sample')")) goto done; /* 不会撤销旧模型已经生效的模板。 */
    sqlite3_bind_int64(q,1,id); /* 历史人物编号保持不变。 */
    if (voice_done(q)) goto done; /* 状态更新失败整体回滚。 */
    if (!quality) { /* 新模板对当前槽位生效前再核验会话。 */
        if (voice_prepare(s->db,&q,"UPDATE slots SET person=(SELECT person FROM enrollment WHERE id=?) WHERE enroll=?")) goto done; /* 旧会话不能改动较新的覆盖。 */
        sqlite3_bind_int64(q,1,id); /* 从同一会话读取人物。 */
        sqlite3_bind_int64(q,2,id); /* 只有仍指向它的槽位受更新。 */
        if (voice_done(q)) goto done; /* 原子发布两端的映射。 */
    }
    if (!voice_sql(s->db,"COMMIT")) return 1; /* 完成一条任务，包括质量拒绝。 */
done:
    voice_sql(s->db,"ROLLBACK"); /* 清除部分事务。 */
    return ret; /* 让后台保留重试机会。 */
}
