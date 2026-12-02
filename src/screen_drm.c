#include <fcntl.h> /* 以只读方式打开 DRM 主节点。 */
#include <stdint.h> /* 用定宽整数接收 DRM 能力值。 */
#include <stdio.h> /* 输出设备信息和错误。 */
#include <unistd.h> /* 关闭 DRM 节点。 */
#include <xf86drm.h> /* 查询驱动支持的显示缓冲能力。 */
#include <xf86drmMode.h> /* 枚举连接器和当前显示模式。 */
#include "screen_drm.h" /* 声明本模块的查询入口。 */

int screen_drm_check(const char *path)
{
    drmModeRes *resources = NULL; /* 持有 DRM 资源列表。 */
    drmModeConnector *connector = NULL; /* 每次循环只持有一个连接器。 */
    const char *name, *status; /* 保存当前连接器的类型名与连接状态。 */
    uint64_t dumb = 0; /* 支持软件直接绘制的显示缓冲时为非零。 */
    int fd, i, j, ret = 0; /* 记录设备、遍历索引和查询结果。 */

    fd = open(path, O_RDONLY | O_CLOEXEC); /* 诊断不写入节点，不主动设置分辨率。 */
    if (0 > fd) { /* 主节点可能不存在或者账户没有读取权限。 */
        perror(path); /* 输出实际节点与系统错误。 */
        return -1; /* 未打开设备，无需清理。 */
    }
    resources = drmModeGetResources(fd); /* 获取可供显示的连接器和控制器。 */
    if (NULL == resources) { /* 渲染节点或 GPU 节点可能没有显示资源。 */
        perror("drmModeGetResources"); /* 报告具体资源查询错误。 */
        ret = -1; /* 查询未完成。 */
        goto out; /* 关闭已经取得的设备。 */
    }

    if (0 != drmGetCap(fd, DRM_CAP_DUMB_BUFFER, &dumb)) { /* 查询驱动是否允许软件绘制缓冲。 */
        perror("drmGetCap DRM_CAP_DUMB_BUFFER"); /* 区分查询失败和明确不支持。 */
        ret = -1; /* 连接器信息仍可以继续输出。 */
    }
    printf("DRM %s: connectors=%d, crtcs=%d, dumb-buffer=%llu\n", path,
           resources->count_connectors, resources->count_crtcs, (unsigned long long)dumb); /* 汇报可用于后续绘图的能力。 */
    for (i = 0; i < resources->count_connectors; i++) { /* 按实际驱动枚举连接器。 */
        connector = drmModeGetConnectorCurrent(fd, resources->connectors[i]); /* 读取内核现有状态，避免强制探测连接器。 */
        if (NULL == connector) { /* 热插拔可使枚举出的连接器消失。 */
            perror("drmModeGetConnectorCurrent"); /* 显示该连接器读取失败。 */
            ret = -1; /* 保留错误，同时检查仍存在的连接器。 */
            continue; /* 继续处理剩余连接器。 */
        }
        name = drmModeGetConnectorTypeName(connector->connector_type); /* 将驱动类型转换为 HDMI-A、DP 等名称。 */
        status = "unknown"; /* 驱动未报告连接时不猜测物理状态。 */
        if (DRM_MODE_CONNECTED == connector->connection) /* 使用 DRM 的连接枚举判断。 */
            status = "connected"; /* 表示驱动检测到接入。 */
        else if (DRM_MODE_DISCONNECTED == connector->connection) /* 只在明确断开时显示断开。 */
            status = "disconnected"; /* 未接屏时仍能完成节点诊断。 */
        printf("  %s-%u: %s, modes=%d\n", NULL == name ? "connector" : name,
               connector->connector_type_id, status, connector->count_modes); /* 显示连接器名、状态及已报告的模式数。 */
        for (j = 0; j < connector->count_modes; j++) { /* 输出驱动列出的每个显示模式。 */
            const drmModeModeInfo *mode = &connector->modes[j]; /* 指向当前连接器所有的模式数据。 */

            printf("    %ux%u @ %u Hz%s\n", (unsigned int)mode->hdisplay, (unsigned int)mode->vdisplay,
                   mode->vrefresh, mode->type & DRM_MODE_TYPE_PREFERRED ? " (preferred)" : ""); /* 可据此确认 1024x600 是否被驱动报告。 */
        }
        drmModeFreeConnector(connector); /* 下一次循环前释放连接器资源。 */
    }
    drmModeFreeResources(resources); /* 所有连接器查询结束后释放资源列表。 */
out:
    if (0 > close(fd)) { /* 正常和异常路径都关闭 DRM 节点。 */
        perror("close DRM"); /* 报告关闭失败。 */
        ret = -1; /* 把异常返回给调用方。 */
    }
    return ret; /* 仅表示诊断调用是否完成。 */
}
