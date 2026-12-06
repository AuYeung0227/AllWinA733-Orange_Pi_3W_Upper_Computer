#include "voice_npu.h" /* 选到 CPU 时不需要厂商库。 */
#include <dlfcn.h> /* 从指定文件加载可选硬件后端。 */
#include <stdio.h> /* 明确输出硬件初始化错误。 */
#include <stdlib.h> /* 读取部署参数并管理句柄。 */
#include <string.h> /* 用 POSIX 函数地址安全初始化调用指针。 */
struct voice_npu {
    void *library,*context; /* 共享对象和该网络的硬件上下文。 */
    int (*run)(void *,const float *,float *); /* 透传硬件运行结果。 */
    void (*close)(void *); /* 调用厂商模块释放设备。 */
};
/* 作用  释放动态加载的 NPU 后端与模型实例。
 * 输入  NPU 实例，可为空。
 * 输出  关闭实例及动态库，无返回值。 */
void voice_npu_close(struct voice_npu *n)
{
    if (!n) return; /* 初始化失败时可统一清理。 */
    if (n->context) n->close(n->context); /* 先归还设备再卸载代码。 */
    if (n->library) dlclose(n->library); /* 减少后台常驻资源。 */
    free(n); /* 释放应用句柄。 */
}
/* 作用  装载 VIPLite 插件并通过其接口打开模型。
 * 输入  NBG 路径及输入输出元素数。
 * 输出  成功返回模块句柄，由调用者关闭，失败返回 NULL。 */
struct voice_npu *voice_npu_open(const char *nb,size_t input,size_t output)
{
    const char *path=getenv("SMARTGLASS_VIP_LIBRARY"); /* 由部署者指定本机厂商模块。 */
    void *(*open_model)(const char *,size_t,size_t)=NULL; /* 模块导出的初始化接口。 */
    if (!path || !nb) return NULL; /* 不猜测模型后端。 */
    struct voice_npu *n=calloc(1,sizeof(*n)); /* 清零确保错误时可回收。 */
    if (!n) return NULL; /* 内存不足。 */
    n->library=dlopen(path,RTLD_NOW|RTLD_LOCAL); /* 所有厂商依赖须可解析。 */
    if (n->library) { /* POSIX 上函数地址通过 dlsym 获取。 */
        void *entry=dlsym(n->library,"smartglass_vip_open"); /* 取构造函数。 */
        memcpy(&open_model,&entry,sizeof(open_model)); /* 避免非标准直接类型转换。 */
        entry=dlsym(n->library,"smartglass_vip_run"); /* 取同步执行入口。 */
        memcpy(&n->run,&entry,sizeof(n->run)); /* 保留精确签名。 */
        entry=dlsym(n->library,"smartglass_vip_close"); /* 取析构接口。 */
        memcpy(&n->close,&entry,sizeof(n->close)); /* 记录清理操作。 */
    }
    if (open_model && n->run && n->close) n->context=open_model(nb,input,output); /* 核验硬件输入输出。 */
    if (!n->context) { /* 选择硬件后端时必须能实际初始化。 */
        fprintf(stderr,"A733 NPU 模型或运行库加载失败\n"); /* 明确报告。 */
        voice_npu_close(n); /* 回收已取得的资源。 */
        return NULL; /* 不偷偷切换成 CPU。 */
    }
    return n; /* 可执行推理。 */
}
/* 作用  通过已绑定的插件执行一次推理。
 * 输入  模块句柄、输入和输出数组。
 * 输出  返回后端运行状态，无有效句柄或缓冲返回 -1。 */
int voice_npu_run(struct voice_npu *n,const float *in,float *out)
{
    return n && in && out?n->run(n->context,in,out):-1; /* 保持厂商失败可见。 */
}
