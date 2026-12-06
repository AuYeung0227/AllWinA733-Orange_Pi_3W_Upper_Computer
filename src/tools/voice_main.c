#include "voice_gallery.h" /* 本机声纹库与音频时间段。 */
#include <errno.h> /* 报告模型和文件故障。 */
#include <stdlib.h> /* 释放 WAV 与解析编号。 */
#include <string.h> /* 命令分发及路径边界。 */
#include <sys/stat.h> /* 限制本机模板及校验文件权限。 */
#include <unistd.h> /* 输出设备判断。 */

/* 作用  从 WAV 计算声纹并按命令导出向量或匹配人物。
 * 输入  模型路径、输入 WAV、可选输出文件和可选人物库。
 * 输出  成功完成所选操作返回 0，失败返回非零。 */
static int vector_file(const char *model,const char *input,const char *output,struct voice_store *store)
{
    float *audio=NULL,vec[VOICE_DIM]; /* 输入 WAV 和只保存在本机的特征。 */
    int32_t n=0; /* 已解析的实际采样数。 */
    int ret=1; /* 默认报告失败。 */
    FILE *f=fopen(input,"rb"); /* 读入指定的 16 kHz 单声道文件。 */
    if (!f) return 1; /* 输入不存在。 */
    int rc=analysis_read_wav(f,&audio,&n); /* 验证 WAV 格式与长度。 */
    fclose(f); /* 模型只持有已解码缓冲。 */
    if (rc) return 1; /* 输入不可分析。 */
    struct voice_embed *e=voice_embed_open(model); /* 采用实际 ONNX 权重生成参照。 */
    if (!e) goto done; /* 模型未能加载。 */
    int count=n>VOICE_WINDOW?VOICE_WINDOW:n; /* 参考试验使用中央固定窗口。 */
    if (voice_embed_run(e,audio+(n-count)/2,(size_t)count,vec)) goto done; /* 与生产相同的模型输入。 */
    if (store) { /* 开放集匹配只留下人物编号和相似度。 */
        char tag[65]; /* 不与其他模型的模板混用。 */
        struct voice_identity hit={0}; /* 短语音默认未知。 */
        if (n>=ANALYSIS_RATE && (voice_digest(model,tag) || voice_gallery_match(store,tag,vec,&hit))) goto done; /* 无法核验模型版本时停止。 */
        printf("person=%d score=%.4f\n",hit.person,hit.score); /* 零号表示未知。 */
        ret=0; /* 结果属于一个已执行完成的判断。 */
        goto done; /* 不将查询声音的向量落盘。 */
    }
    f=fopen(output,"wbx"); /* 私有测试向量禁止覆盖现有文件。 */
    if (!f) goto done; /* 拒绝覆盖测试以外的数据。 */
    size_t wrote=fwrite(vec,sizeof(*vec),VOICE_DIM,f); /* 保存供两后端复核的本地浮点值。 */
    rc=fclose(f); /* 检查真正写盘时的错误。 */
    if (wrote==VOICE_DIM && !rc) ret=0; /* 只有完整向量才报告成功。 */
    else unlink(output); /* 仅清理本次创建的残缺文件。 */
done:
    voice_embed_close(e); /* 释放 CPU 模型。 */
    free(audio); /* 回收音频数据。 */
    return ret; /* 不打印声纹本身。 */
}

/* 作用  分发声纹模板提取、人物命名、查询和向量命令。
 * 输入  命令行参数个数和参数数组。
 * 输出  成功返回 0，使用或执行错误返回非零退出码。 */
int main(int argc,char **argv)
{
    struct voice_store s; /* 本地录音根下的语音库。 */
    struct analysis_options opt={.threads=1,.speaker_count=-1}; /* 自动检查多说话人。 */
    char tag[65],*end=NULL; /* 版本主键和编号解析。 */
    int ret=1; /* 默认向服务报告失败。 */
    umask(0077); /* 所有输出均只允许当前用户读写。 */
    if (argc==5 && !strcmp(argv[1],"vector")) return vector_file(argv[2],argv[3],argv[4],NULL); /* 离线校准与 CPU/NPU 比较入口。 */
    if (argc<3 || (strcmp(argv[1],"name") && strcmp(argv[1],"extract") && strcmp(argv[1],"status") && strcmp(argv[1],"match"))) { /* 明确每个入口。 */
        fputs("用法：smartglass_voice extract 录音根 声纹模型 VAD 分段模型 CAM++；name 录音根 人物编号 显示名；status 录音根；vector 模型 WAV 新文件\n",stderr); /* 说明本地路径与操作。 */
        return 2; /* 返回参数错误。 */
    }
    if (voice_store_open(&s,argv[2])) return 1; /* 本地资料必须可打开。 */
    if (argc==5 && !strcmp(argv[1],"match")) /* 查询音频的身份与稳定编号。 */
        ret=vector_file(argv[3],argv[4],NULL,&s); /* 同一声纹前端直接查询当前本地人物库。 */
    else if (argc==5 && !strcmp(argv[1],"name")) { /* 修改名字不改变身份编号。 */
        long id=strtol(argv[3],&end,10); /* 核验完整十进制编号。 */
        if (id>0 && id<=INT_MAX && *end==0) ret=voice_set_name(&s,(int)id,argv[4])!=0; /* 提交合法人物。 */
    } else if (argc==7 && !strcmp(argv[1],"extract")) { /* 依次处理完整登记，可以重启重试。 */
        opt.vad=argv[4]; /* 有效语音检测模型。 */
        opt.segmentation=argv[5]; /* 按声源检查多人混说。 */
        opt.embedding=argv[6]; /* 聚类与单人质量检查。 */
        if (!voice_digest(argv[3],tag)) { /* 只对当前的完整权重建库。 */
            int done; /* 每次提取一份以缩短持锁时间。 */
            do { /* 重启后能够继续处理尚未完成的登记。 */
                done=voice_gallery_extract(&s,argv[3],tag,&opt); /* 原子启用或拒绝。 */
            } while (done>0); /* 排空后立即退回，释放内存。 */
            ret=done<0; /* 保留实际故障。 */
        }
    } else if (argc==3 && !strcmp(argv[1],"status")) { /* 仅输出状态计数。 */
        sqlite3_stmt *q=NULL; /* 避免在控制台打印人物与声纹。 */
        if (!voice_prepare(s.db,&q,"SELECT state,COUNT(*) FROM enrollment GROUP BY state ORDER BY state")) { /* 本机诊断。 */
            int rc; /* 查看查询是否完整结束。 */
            while ((rc=sqlite3_step(q))==SQLITE_ROW) printf("%s\t%d\n",sqlite3_column_text(q,0),sqlite3_column_int(q,1)); /* 分类计数。 */
            sqlite3_finalize(q); /* 结束读事务。 */
            ret=rc!=SQLITE_DONE; /* 错误需要暴露。 */
        }
    }
    voice_store_close(&s); /* 所有命令最终释放数据库。 */
    return ret; /* 告知服务或操作者本次执行结果。 */
}
