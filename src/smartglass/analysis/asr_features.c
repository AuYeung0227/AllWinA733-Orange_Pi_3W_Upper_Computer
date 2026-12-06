#include "asr_features.h" /* 与当前中文 SenseVoice 模型匹配的前处理。 */
#include <fftw3.h> /* 利用系统实数 FFT 库计算每帧频谱。 */
#include <float.h> /* 对数能量的最小正值。 */
#include <math.h> /* Mel 频率、窗、对数。 */
#include <stdlib.h> /* 分配短句特征矩阵。 */
#include <string.h> /* 合并相邻帧。 */
#define ASR_PI 3.14159265358979323846 /* 不依赖非标准 M_PI。 */
struct asr_features {
    fftwf_plan plan; /* 一条录音分析阶段复用。 */
    float frame[512],window[400]; /* 25 ms 窗补零至 512 点。 */
    fftwf_complex spectrum[257]; /* 实信号独立频率系数。 */
    float mel[80][256]; /* 每一个滤波器在半谱上的三角权重。 */
};
/* 作用  准备可在多句间复用的音频特征提取器。
 * 输入  无参数。
 * 输出  返回包含滤波器和 FFT 计划的句柄，失败返回 NULL。 */
struct asr_features *asr_features_open(void)
{
    struct asr_features *f=calloc(1,sizeof(*f)); /* 权重表零值表示频率区间之外。 */
    if (!f) return NULL; /* 无足够内存。 */
    f->plan=fftwf_plan_dft_r2c_1d(512,f->frame,f->spectrum,FFTW_ESTIMATE); /* 避免在板上耗时搜索。 */
    if (!f->plan) { /* 无法创建 FFT 计划。 */
        free(f); /* 没有其他资源。 */
        return NULL; /* 返回初始化失败。 */
    }
    for (int i=0;i<400;i++) f->window[i]=(float)(0.54-0.46*cos(2*ASR_PI*i/399.0)); /* 对称 Hamming 窗。 */
    double lo=1127*log1p(20.0/700),hi=1127*log1p(8000.0/700); /* 20 Hz 到奈奎斯特频率。 */
    double width=(hi-lo)/81; /* 八十个三角中心加两个边界。 */
    for (int m=0;m<80;m++) { /* 每条滤波器在 Mel 域等间距。 */
        double center=lo+(m+1)*width; /* 当前滤波器的最高点。 */
        for (int k=0;k<256;k++) { /* Kaldi 的滤波器不使用奈奎斯特点。 */
            double hz=(double)k*16000/512; /* FFT 频点转为 Hz。 */
            double weight=1-fabs(1127*log1p(hz/700)-center)/width; /* 三角形分段线性权重。 */
            if (weight>0) f->mel[m][k]=(float)weight; /* 区间外的值保持零。 */
        }
    }
    return f; /* 可处理多个短句。 */
}
/* 作用  释放特征计算的 FFT 计划和工作内存。
 * 输入  提取器句柄 f，可为空。
 * 输出  无返回值，释放后不再使用句柄。 */
void asr_features_close(struct asr_features *f)
{
    if (!f) return; /* 允许部分初始化后清理。 */
    fftwf_destroy_plan(f->plan); /* 释放 FFTW 分配的资料。 */
    free(f); /* 回收模板。 */
}
/* 作用  将一个语音片段转成 SenseVoice 编码器特征。
 * 输入  提取器、浮点样本及个数、模型均值和缩放系数。
 * 输出  成功返回 0，out 为需释放的特征矩阵，frames 为帧数。失败返回 -1。 */
int asr_features_run(struct asr_features *f,const float *audio,int n,const float *mean,const float *scale,float **out,int *frames)
{
    if (!f || n<1360 || n>16000*10) return -1; /* 至少七个完整窗，最多十秒。 */
    int nraw=1+(n-400)/160; /* 每十毫秒移动一帧，舍弃两端不足的窗。 */
    int groups=1+(nraw-7)/6; /* 7 帧拼接，步幅为 6。 */
    float *raw=malloc((size_t)nraw*80*sizeof(float)); /* 一帧八十个 Mel 能量。 */
    float *stacked=malloc((size_t)groups*560*sizeof(float)); /* 编码器需要的 LFR 张量。 */
    if (!raw || !stacked) { /* 避免残余半个分配。 */
        free(raw); /* 回收已分配的滤波器矩阵。 */
        free(stacked); /* 回收已分配的输出。 */
        return -1; /* 交由分析任务重试。 */
    }
    for (int i=0;i<nraw;i++) { /* 计算当前句子的所有有效窗。 */
        const float *p=audio+i*160; /* 定位到原 PCM。 */
        float dc=0,power[256],prev=0; /* 每帧独立去直流与预加重。 */
        for (int j=0;j<400;j++) dc+=p[j]*32768.0f; /* 官方模型接收 PCM16 幅值。 */
        dc/=400; /* 估计该帧的直流分量。 */
        for (int j=0;j<400;j++) { /* 与 Kaldi 顺序相同，先去均值再预加重。 */
            float now=p[j]*32768.0f-dc; /* 恢复幅度，去掉均值。 */
            if (!j) prev=now; /* 首样点用自己作为前一个样本。 */
            f->frame[j]=(now-0.97f*prev)*f->window[j]; /* 叠加 Hamming 窗。 */
            prev=now; /* 保留未预加重的上一个采样。 */
        }
        memset(f->frame+400,0,112*sizeof(float)); /* 后 112 个位置按零补足。 */
        fftwf_execute(f->plan); /* 使用真实前处理频谱。 */
        for (int k=0;k<256;k++) power[k]=f->spectrum[k][0]*f->spectrum[k][0]+f->spectrum[k][1]*f->spectrum[k][1]; /* 计算功率谱。 */
        for (int m=0;m<80;m++) { /* 每条滤波器独立取对数。 */
            float energy=0; /* 当前频带能量。 */
            for (int k=0;k<256;k++) energy+=power[k]*f->mel[m][k]; /* 对功率按三角权重求和。 */
            raw[i*80+m]=logf(fmaxf(energy,FLT_EPSILON)); /* 防止静音产生负无穷大。 */
        }
    }
    for (int g=0;g<groups;g++) { /* 按模型元数据做叠帧及 CMVN。 */
        for (int j=0;j<560;j++) stacked[g*560+j]=(raw[g*6*80+j]+mean[j])*scale[j]; /* 加负均值，再乘标准差倒数。 */
    }
    free(raw); /* 仅把叠帧传给编码器。 */
    *out=stacked; /* 移交特征矩阵的所有权。 */
    *frames=groups; /* 长度传给模型的 x_length。 */
    return 0; /* 前处理顺利完成。 */
}
