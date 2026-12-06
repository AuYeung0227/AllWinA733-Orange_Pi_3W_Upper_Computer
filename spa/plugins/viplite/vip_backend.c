#include <vip_lite.h> /* 全志 A733 SDK v2.0 的用户态接口。 */
#include <stdint.h> /* 严格验证输入输出长度。 */
#include <pthread.h> /* 同一进程的多个硬件网络共用驱动生命周期。 */
#include <stdio.h> /* 输出实际运行次数和耗时。 */
#include <stdlib.h> /* 只分配当前模型所需句柄。 */
#include <string.h> /* 精确识别诊断开关。 */
#include <time.h> /* 测量真实 vip_run_network 调用。 */
__extension__ typedef _Float16 half_value; /* 本板 GCC 支持 IEEE 754 半精度。 */
static pthread_mutex_t driver_lock=PTHREAD_MUTEX_INITIALIZER; /* 串行操作厂商全局驱动。 */
static unsigned driver_users; /* 最后一个模型退出才关闭设备。 */
struct vip_model {
    vip_network network; /* 已由驱动加载的 NBG。 */
    vip_buffer input,output; /* 独占的设备输入输出。 */
    size_t ni,no; /* 用元素数限制读写。 */
    int initialized,prepared; /* 按成功取得的资源释放。 */
    unsigned runs; /* 实际硬件执行次数。 */
    double millis; /* 实际硬件运行调用累计耗时。 */
    int profile; /* 开启后才额外测量 CPU 与设备缓冲的交接。 */
    double input_ms, output_ms; /* 分别累计输入准备和结果读回，单位为毫秒。 */
};

/* 作用  计算一次 VIP 操作的计时差。
 * 输入  开始和结束的 timespec。
 * 输出  返回两者间隔的毫秒数。 */
static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (end.tv_sec - start.tv_sec) * 1000.0 +
           (end.tv_nsec - start.tv_nsec) / 1000000.0; /* 时间来自同一个单调时钟。 */
}
/* 作用  释放 VIP 网络、缓冲和本实例占用的驱动引用。
 * 输入  后端实例指针，可为空。
 * 输出  原地释放相关资源，无返回值。 */
void smartglass_vip_close(void *ctx)
{
    struct vip_model *v=ctx; /* 统一回收中途失败的对象。 */
    if (!v) return; /* 允许传入空对象。 */
    if (v->prepared) vip_finish_network(v->network); /* 先停止网络对缓冲区的使用。 */
    if (v->output) vip_destroy_buffer(v->output); /* 释放输出显存。 */
    if (v->input) vip_destroy_buffer(v->input); /* 释放输入显存。 */
    if (v->network) vip_destroy_network(v->network); /* 卸载当前权重。 */
    if (v->initialized) { /* 本对象成功取得了一个驱动引用。 */
        pthread_mutex_lock(&driver_lock); /* 保护进程内引用计数。 */
        if (!--driver_users) vip_destroy(); /* 其余网络还在使用时保留驱动。 */
        pthread_mutex_unlock(&driver_lock); /* 允许加载新网络。 */
    }
    if (v->runs) fprintf(stderr,"A733 VIPLite runs=%u hardware_ms=%.3f layer=%zux%zu\n",v->runs,v->millis,v->ni,v->no); /* 实际执行次数可分别核对声纹、编码器与词表层。 */
    if (v->profile && v->runs) /* 只在排查硬件边界时输出，避免逐帧打印影响计时。 */
        fprintf(stderr, "profile layer=%zux%zu input_ms=%.3f output_ms=%.3f\n",
                v->ni, v->no, v->input_ms, v->output_ms); /* 包含映射、格式转换和缓存同步。 */
    free(v); /* 最后释放宿主结构。 */
}
/* 作用  依据驱动公布的张量属性创建和绑定设备缓冲。
 * 输入  网络、输入输出方向、预期元素数及缓冲句柄输出地址。
 * 输出  成功绑定返回 VIP_SUCCESS，属性或分配失败返回 -1，绑定故障返回驱动状态。 */
static int make_io(vip_network net,int output,size_t elements,vip_buffer *buf)
{
    vip_buffer_create_params_t p={0}; /* 向驱动查询真实格式。 */
    vip_status_e (*query)(vip_network,vip_uint32_t,vip_enum,void *)=output?vip_query_output:vip_query_input; /* 两侧使用同一属性集合。 */
    p.memory_type=VIP_BUFFER_MEMORY_TYPE_DEFAULT; /* 使用支持缓存同步的设备缓冲。 */
    if (query(net,0,VIP_BUFFER_PROP_DATA_FORMAT,&p.data_format)!=VIP_SUCCESS ||
        query(net,0,VIP_BUFFER_PROP_NUM_OF_DIMENSION,&p.num_of_dims)!=VIP_SUCCESS ||
        query(net,0,VIP_BUFFER_PROP_SIZES_OF_DIMENSION,p.sizes)!=VIP_SUCCESS ||
        query(net,0,VIP_BUFFER_PROP_QUANT_FORMAT,&p.quant_format)!=VIP_SUCCESS) return -1; /* 属性不完整时停止。 */
    if (p.data_format!=VIP_BUFFER_FORMAT_FP16 || p.quant_format!=VIP_BUFFER_QUANTIZE_NONE || !p.num_of_dims || p.num_of_dims>sizeof(p.sizes)/sizeof(p.sizes[0])) return -1; /* 对应经验证的浮点投影图。 */
    size_t count=1; /* 乘积必须恰好等于模型宣称的维数。 */
    for (unsigned i=0;i<p.num_of_dims;i++) { /* 检查各个维度和整数上界。 */
        if (!p.sizes[i] || count>elements/p.sizes[i]) return -1; /* 防止误用不同模型。 */
        count*=p.sizes[i]; /* 累计本次张量维度。 */
    }
    if (count!=elements || vip_create_buffer(&p,0,buf)!=VIP_SUCCESS) return -1; /* 检查设备分配结果。 */
    return output?vip_set_output(net,0,*buf):vip_set_input(net,0,*buf); /* 将缓冲绑定到正确的位置。 */
}
/* 作用  加载板端 NBG 模型并准备设备输入输出。
 * 输入  模型路径和输入、输出张量元素数。
 * 输出  成功返回实例并由调用者关闭，失败返回 NULL。 */
void *smartglass_vip_open(const char *path,size_t input,size_t output)
{
    struct vip_model *v=calloc(1,sizeof(*v)); /* 新网络使用独立状态。 */
    if (!v) return NULL; /* 内存不足。 */
    const char *profile = getenv("SMARTGLASS_PROFILE"); /* 每个网络只读取一次诊断设置。 */
    v->profile = profile && !strcmp(profile, "1"); /* 正常推理只保留原有的驱动计时。 */
    pthread_mutex_lock(&driver_lock); /* 同时只做一次全局初始化。 */
    int available=driver_users || vip_init()==VIP_SUCCESS; /* 后续网络沿用已初始化的设备。 */
    if (available) driver_users++; /* 在释放锁之前取得引用。 */
    pthread_mutex_unlock(&driver_lock); /* 网络加载可独立进行。 */
    if (!available) goto fail; /* 设备无法启动时不尝试创建网络。 */
    v->initialized=1; /* 后续必须释放驱动。 */
    if (vip_create_network(path,0,VIP_CREATE_NETWORK_FROM_FILE,&v->network)!=VIP_SUCCESS || vip_prepare_network(v->network)!=VIP_SUCCESS) goto fail; /* 加载指定的板端二进制。 */
    v->prepared=1; /* 记录已准备状态。 */
    if (make_io(v->network,0,input,&v->input) || make_io(v->network,1,output,&v->output)) goto fail; /* 构造并核验两个硬件缓冲。 */
    v->ni=input; /* 输入浮点数数量。 */
    v->no=output; /* 输出浮点数数量。 */
    return v; /* 上层可开始硬件调用。 */
fail:
    smartglass_vip_close(v); /* 按取得顺序逆向清理。 */
    return NULL; /* 初始化失败可由部署工具定位。 */
}
/* 作用  提交一次硬件推理并将结果拷回主存。
 * 输入  后端实例、float 输入和输出数组。
 * 输出  成功填写输出返回 0，缓冲或驱动错误返回 -1。 */
int smartglass_vip_run(void *ctx,const float *input,float *output)
{
    struct vip_model *v=ctx; /* 此调用只运行所选网络。 */
    struct timespec begin,end; /* 单调时钟用于实测。 */
    struct timespec input_start, output_end; /* 可选测量驱动调用两侧的开销。 */
    int profile = v->profile && !clock_gettime(CLOCK_MONOTONIC, &input_start); /* 读时钟失败时仍执行模型。 */
    half_value *in=vip_map_buffer(v->input); /* 把本次输入映射到用户态。 */
    if (!in) return -1; /* 无可写设备缓冲。 */
    for (size_t i=0;i<v->ni;i++) in[i]=(half_value)input[i]; /* 以正确的 FP16 格式提交。 */
    vip_unmap_buffer(v->input); /* 结束 CPU 端写入。 */
    if (vip_flush_buffer(v->input,VIP_BUFFER_OPER_TYPE_FLUSH)!=VIP_SUCCESS) return -1; /* 保证 NPU 看见最新样本。 */
    clock_gettime(CLOCK_MONOTONIC,&begin); /* 硬件执行计时起点。 */
    if (vip_run_network(v->network)!=VIP_SUCCESS) return -1; /* 每次都检查真实设备返回码。 */
    clock_gettime(CLOCK_MONOTONIC,&end); /* 硬件执行计时终点。 */
    v->runs++; /* 只记录成功执行。 */
    v->millis += elapsed_ms(begin, end); /* 这一项只计同步驱动调用。 */
    if (vip_flush_buffer(v->output,VIP_BUFFER_OPER_TYPE_INVALIDATE)!=VIP_SUCCESS) return -1; /* 让 CPU 读取设备刚写入的数据。 */
    const half_value *out=vip_map_buffer(v->output); /* 输出只读。 */
    if (!out) return -1; /* 输出映射失败。 */
    for (size_t i=0;i<v->no;i++) output[i]=(float)out[i]; /* 转回给上位机计算的浮点格式。 */
    vip_unmap_buffer(v->output); /* 不跨调用持有映射。 */
    if (profile && !clock_gettime(CLOCK_MONOTONIC, &output_end)) { /* 成功完成本次结果读回才累计。 */
        v->input_ms += elapsed_ms(input_start, begin); /* 包含输入转换、映射及刷缓存。 */
        v->output_ms += elapsed_ms(end, output_end); /* 包含输出缓存同步、映射及转换。 */
    }
    return 0; /* 完成一次实际 NPU 推理。 */
}
