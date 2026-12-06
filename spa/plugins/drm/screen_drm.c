#include <fcntl.h> /* 以只读方式打开 DRM 主节点。 */
#include <errno.h> /* 区分延时被信号打断与实际失败。 */
#include <stdint.h> /* 用定宽整数接收 DRM 能力值。 */
#include <stdio.h> /* 输出设备信息和错误。 */
#include <sys/mman.h> /* 映射供软件绘制的显示缓冲。 */
#include <time.h> /* 限制 HDMI 测试图的显示时间。 */
#include <unistd.h> /* 关闭 DRM 节点。 */
#include <drm_fourcc.h> /* 明确指定 XRGB8888 像素布局。 */
#include <drm_mode.h> /* 创建、映射和销毁显示缓冲。 */
#include <xf86drm.h> /* 查询驱动支持的显示缓冲能力。 */
#include <xf86drmMode.h> /* 枚举连接器和当前显示模式。 */
#include "screen_drm.h" /* 声明本模块的查询入口。 */
#include "screen_panel.h" /* 使用同一显存路径绘制录音界面。 */

/* 作用  枚举 DRM 输出并报告连接与显示模式。
 * 输入  DRM 设备路径。
 * 输出  打印设备信息，成功返回 0，失败返回 -1。 */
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

/* 作用  查找当前已连接且有显示模式的 HDMI。
 * 输入  DRM 描述符和已获取的显示资源。
 * 输出  返回选中的连接器，由调用者释放，未找到返回 NULL。 */
static drmModeConnector *screen_drm_hdmi(int fd, const drmModeRes *resources)
{
    drmModeConnector *selected = NULL, *current; /* 只保留一个可测试的 HDMI 接口。 */
    int i; /* 遍历驱动实际报告的连接器。 */

    for (i = 0; i < resources->count_connectors; i++) { /* 查询当前 DRM 卡能提供的物理输出。 */
        current = drmModeGetConnector(fd, resources->connectors[i]); /* 读取接入状态及可用时序。 */
        if (NULL == current) /* 连接器可能在枚举过程中变化。 */
            continue; /* 下一个输出仍可能有效。 */
        if ((DRM_MODE_CONNECTOR_HDMIA != current->connector_type && DRM_MODE_CONNECTOR_HDMIB != current->connector_type) ||
            DRM_MODE_CONNECTED != current->connection || 0 >= current->count_modes) { /* 必须确实接了 HDMI，并有驱动给出的模式。 */
            drmModeFreeConnector(current); /* 不保留不参与本次测试的对象。 */
            continue; /* 不把 DP 或写回设备用作 HDMI。 */
        }
        if (NULL != selected) { /* 多个 HDMI 均已接入时不擅自选择。 */
            drmModeFreeConnector(current); /* 释放这次读出的对象。 */
            drmModeFreeConnector(selected); /* 释放之前的候选。 */
            fprintf(stderr, "找到多个可用 HDMI，无法确定测试屏。\n"); /* 避免改到另一台显示器上。 */
            return NULL; /* 不建立显示缓冲。 */
        }
        selected = current; /* 暂存唯一已接 HDMI。 */
    }
    if (NULL == selected) /* 当前卡没有检测到可显示的 HDMI。 */
        fprintf(stderr, "未找到已连接且有可用模式的 HDMI。\n"); /* 与缺少 DRM 节点或权限区分。 */
    return selected; /* 若找到则由调用者释放。 */
}

/* 作用  为 HDMI 选择可用的显示控制器。
 * 输入  DRM 描述符、显示资源和目标连接器。
 * 输出  返回可用 CRTC 编号，无法选择时返回 0。 */
static uint32_t screen_drm_idle_crtc(int fd, const drmModeRes *resources, const drmModeConnector *connector)
{
    drmModeEncoder *encoder; /* 每次只持有一个连接器可用的编码器。 */
    drmModeCrtc *crtc; /* 当前候选输出的实际占用状态。 */
    uint32_t available = 0, candidate = 0; /* 编码器支持的 CRTC 集合与选中的空闲 ID。 */
    int i, busy; /* 依次检查接口是否已绑定及空闲 CRTC。 */

    if (0 != connector->encoder_id) { /* 确认 HDMI 自己没有被现有会话配置。 */
        encoder = drmModeGetEncoder(fd, connector->encoder_id); /* 读取连接器当前映射。 */
        if (NULL == encoder) /* 未确认当前状态时保持原画面。 */
            return 0; /* 放弃本次显示测试。 */
        busy = 0 != encoder->crtc_id; /* 当前已有输出路由时不抢占。 */
        drmModeFreeEncoder(encoder); /* 释放已核查的对象。 */
        if (busy) /* 已有 HDMI 路由时即使其他 CRTC 空闲也不改。 */
            return 0; /* 保留当前桌面或显示会话。 */
    }
    for (i = 0; i < connector->count_encoders; i++) { /* 汇总 HDMI 驱动允许使用的 CRTC 位图。 */
        encoder = drmModeGetEncoder(fd, connector->encoders[i]); /* 取得当前编码器。 */
        if (NULL == encoder) /* 部分编码器信息可能不可用。 */
            continue; /* 其他编码器仍可用于输出。 */
        available |= encoder->possible_crtcs; /* 位次对应 resources 的 CRTC 顺序。 */
        drmModeFreeEncoder(encoder); /* 该编码器本身不需要保留。 */
    }
    for (i = 0; i < resources->count_crtcs && i < 32; i++) { /* 可用位图最多 32 位。 */
        if (0 == (available & (UINT32_C(1) << i))) /* 当前 HDMI 无法从这路 CRTC 输出。 */
            continue; /* 尝试下一路。 */
        crtc = drmModeGetCrtc(fd, resources->crtcs[i]); /* 查询当前是否配置图像或模式。 */
        if (NULL == crtc) /* 无法确认空闲时不占用。 */
            continue; /* 尝试另一路。 */
        if (!crtc->mode_valid && 0 == crtc->buffer_id) /* 仅使用没有现存输出配置的 CRTC。 */
            candidate = crtc->crtc_id; /* 测试结束可安全恢复为禁用。 */
        drmModeFreeCrtc(crtc); /* 释放该路显示参数的快照。 */
        if (0 != candidate) /* 已找到空闲且可用的控制器。 */
            break; /* 无需访问其他输出。 */
    }
    return candidate; /* 零表示没有可安全测试的控制器。 */
}

/* 作用  按程序的显示优先级选择 HDMI 模式。
 * 输入  带模式列表的连接器。
 * 输出  返回连接器内部的模式指针，具体选择取决于公布的模式。 */
static drmModeModeInfo *screen_drm_select_mode(drmModeConnector *connector)
{
    drmModeModeInfo *mode = &connector->modes[0]; /* 确认模式至少有一个后调用。 */
    int i, score, best = -1; /* 先按实际面板目标尺寸，再按显示器首选排序。 */

    for (i = 0; i < connector->count_modes; i++) { /* 只在显示器报告的模式中选择。 */
        drmModeModeInfo *current = &connector->modes[i]; /* 借用连接器持有的模式对象。 */

        score = (1024 == current->hdisplay && 600 == current->vdisplay) ? 2 : 0; /* 项目屏幕目标为 1024×600。 */
        score += 0 != (current->type & DRM_MODE_TYPE_PREFERRED); /* 同分辨率时选择驱动首选。 */
        if (score > best) { /* 找到更适合当前屏幕的已知模式。 */
            best = score; /* 保留优先级供下一轮比较。 */
            mode = current; /* 保存仍由连接器管理的指针。 */
        }
    }
    return mode; /* 连接器释放前有效。 */
}

/* 作用  向 DRM 缓冲区绘制测试画面。
 * 输入  像素地址、每行字节数、宽和高。
 * 输出  原地写入图像，无返回值。 */
static void screen_drm_draw(uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height)
{
    static const uint32_t colors[] = {0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x000000}; /* 直接用标准 XRGB8888 色条检查通道。 */
    unsigned int x, y, i; /* 验证可见区和中心位置。 */
    uint32_t *row; /* 当前行的可见起点。 */

    for (y = 0; y < height; y++) { /* 根据 DRM 返回的字节步长逐行定位。 */
        row = pixels + (size_t)y * (pitch / sizeof(*row)); /* 行末内核填充不参与绘制。 */
        for (x = 0; x < width; x++) { /* 只访问可见宽高范围。 */
            i = (unsigned int)((uint64_t)x * 8 / width); /* 将横坐标分配到八段色条。 */
            if (0 == x || x == width - 1 || 0 == y || y == height - 1) /* 四条边用于观察裁切。 */
                i = 0; /* 边框使用白色。 */
            else if (y == height / 2 || x == width / 2) /* 以十字线显示可见区中心。 */
                i = 7; /* 十字线使用黑色。 */
            row[x] = colors[i]; /* 按当前平台本机 XRGB8888 格式写入。 */
        }
    }
}

/* 作用  配置 DRM 输出、显示面板或测试图并在退出时恢复。
 * 输入  设备路径、停止标志及可选面板。
 * 输出  成功返回 0，设置、显示或恢复失败返回 -1。 */
int screen_drm_run(const char *path, const volatile sig_atomic_t *stop, struct screen_panel *panel)
{
    drmModeRes *resources = NULL; /* 设备资源列表。 */
    drmModeConnector *connector = NULL; /* 已确定的 HDMI 接口。 */
    drmModeModeInfo *mode; /* 借用连接器报告的真实时序。 */
    struct drm_mode_create_dumb dumb = {0}; /* 定义软件绘制的缓冲区以及驱动返回的步长。 */
    struct drm_mode_map_dumb mapping = {0}; /* 获取映射偏移。 */
    struct drm_mode_destroy_dumb destroy = {0}; /* 收尾时传回驱动缓冲句柄。 */
    struct timespec remaining = {.tv_sec = 8}; /* 测试图最多显示八秒。 */
    uint32_t crtc, fb = 0, handles[4] = {0}, pitches[4] = {0}, offsets[4] = {0}; /* 使用一个平面的 XRGB8888 输出。 */
    void *base = MAP_FAILED; /* 映射失败时按同一清理路径回收资源。 */
    int fd, enabled = 0, ret = -1; /* 只有实测图案输出和回退均成功才返回零。 */

    fd = open(path, O_RDWR | O_CLOEXEC); /* 显示测试需要可写的 DRM 主节点。 */
    if (0 > fd) { /* 文件不存在或账号没有显示权限。 */
        perror(path); /* 报告设备错误。 */
        return -1; /* 此时没有资源需要清理。 */
    }
    resources = drmModeGetResources(fd); /* 查找实际拥有显示资源的卡。 */
    if (NULL == resources) { /* GPU 渲染节点不能设置 HDMI。 */
        perror("drmModeGetResources"); /* 保留资源查询错误。 */
        goto out; /* 关闭节点。 */
    }
    connector = screen_drm_hdmi(fd, resources); /* 只接受明确接入且报告模式的 HDMI。 */
    if (NULL == connector || *stop) /* 无测试屏或用户取消时保持输出不变。 */
        goto out; /* 释放已取得的查询对象。 */
    if (0 != drmSetMaster(fd)) { /* 只在能够取得控制权时进行模式设置。 */
        perror("drmSetMaster"); /* 桌面或其他进程已占用时保留原因。 */
        goto out; /* 不接管正在使用的显示。 */
    }
    crtc = screen_drm_idle_crtc(fd, resources, connector); /* 找到与 HDMI 配套且未使用的显示控制器。 */
    if (0 == crtc) { /* 已运行的屏幕会话应保留原样。 */
        fprintf(stderr, "HDMI 已配置或没有可用的空闲显示控制器。\n"); /* 使用独立显示测试时需要空闲输出。 */
        goto out; /* 关闭文件会释放本进程取得的控制权。 */
    }
    mode = screen_drm_select_mode(connector); /* 从实际时序中优先选 1024×600。 */
    dumb.width = mode->hdisplay; /* 使用所选模式的可见宽度。 */
    dumb.height = mode->vdisplay; /* 使用所选模式的可见高度。 */
    dumb.bpp = 32; /* XRGB8888 每像素占四字节。 */
    if (0 > drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &dumb)) { /* 让驱动分配可扫描输出的缓冲区。 */
        perror("DRM_IOCTL_MODE_CREATE_DUMB"); /* 保留驱动返回的错误。 */
        goto out; /* 显示尚未被改变。 */
    }
    if (0 == dumb.width || 0 == dumb.height || 0 == dumb.handle || 0 != dumb.pitch % sizeof(uint32_t) ||
        (uint64_t)dumb.width * sizeof(uint32_t) > dumb.pitch ||
        (uint64_t)dumb.pitch * dumb.height > dumb.size || SIZE_MAX < dumb.size) { /* 映射前验证可见行、字节步长和总容量。 */
        fprintf(stderr, "DRM 报告的显示缓冲范围无效。\n"); /* 拒绝可能越界的绘图。 */
        goto out; /* 销毁已创建但未使用的缓冲。 */
    }
    mapping.handle = dumb.handle; /* 获取同一缓冲的映射偏移。 */
    if (0 > drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mapping)) { /* 内核只允许映射经过验证的缓冲。 */
        perror("DRM_IOCTL_MODE_MAP_DUMB"); /* 不用任意偏移重试。 */
        goto out; /* 回收当前缓冲。 */
    }
    base = mmap(NULL, (size_t)dumb.size, PROT_WRITE, MAP_SHARED, fd, (off_t)mapping.offset); /* 按内核给出的偏移映射显存。 */
    if (MAP_FAILED == base) { /* 检查资源映射结果。 */
        perror("mmap DRM"); /* 输出系统错误。 */
        goto out; /* 回收已取得的显示缓冲。 */
    }
    if (NULL == panel) /* 测试图模式不需要加载字体或扫描录音。 */
        screen_drm_draw(base, dumb.pitch, dumb.width, dumb.height); /* 在提交输出前生成色条。 */
    else /* 界面复用同一个已检查的显示缓冲。 */
        screen_panel_paint(panel, base, dumb.pitch, dumb.width, dumb.height); /* 先画初始界面，避免输出空画面。 */
    handles[0] = dumb.handle; /* 第一平面使用已创建的缓冲。 */
    pitches[0] = dumb.pitch; /* 告知内核实际每行字节数。 */
    if (0 != drmModeAddFB2(fd, dumb.width, dumb.height, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &fb, 0)) { /* 创建当前模式的扫描缓冲。 */
        perror("drmModeAddFB2"); /* 显示驱动可能不接受该格式。 */
        goto out; /* 释放映射和绘图缓冲。 */
    }
    if (*stop) /* 启用显示前再次检查用户请求。 */
        goto out; /* 画面保持原状。 */
    if (0 != drmModeSetCrtc(fd, crtc, fb, 0, 0, &connector->connector_id, 1, mode)) { /* 临时启用 HDMI 输出测试图。 */
        perror("drmModeSetCrtc"); /* 由驱动验证该连接器和模式。 */
        goto out; /* 发生错误时清理本进程缓冲。 */
    }
    enabled = 1; /* 收尾时只禁用自己刚启用的输出。 */
    if (NULL != panel) { /* 界面显示后进入输入处理循环。 */
        ret = screen_panel_loop(panel, base, dumb.pitch, dumb.width, dumb.height, stop); /* 直到用户退出或设备出错。 */
        goto out; /* 界面和色条共用原来的释放顺序。 */
    }
    printf("HDMI 测试图 %ux%u @ %u Hz，八秒后退出。\n", dumb.width, dumb.height, mode->vrefresh); /* 汇报已提交的输出模式。 */
    fflush(stdout); /* 经 SSH 调用时立即显示结果。 */
    while (!*stop && 0 > nanosleep(&remaining, &remaining)) { /* 用户可用 Ctrl+C 提前结束。 */
        if (EINTR != errno) { /* 非信号打断属于真正的延时错误。 */
            perror("HDMI test nanosleep"); /* 输出内核报告的原因。 */
            goto out; /* 错误路径也恢复空闲状态。 */
        }
    }
    ret = 0; /* 测试图已送到输出，等待时间结束。 */
out:
    if (enabled && 0 != drmModeSetCrtc(fd, crtc, 0, 0, 0, NULL, 0, NULL)) { /* 恢复本次测试前的空闲输出。 */
        perror("restore idle HDMI"); /* 模式通过后仍要检查清理。 */
        ret = -1; /* 向用户报告恢复异常。 */
    }
    if (0 != fb && 0 != drmModeRmFB(fd, fb)) { /* 删除本进程创建的扫描缓冲。 */
        perror("drmModeRmFB"); /* 保留释放失败的原因。 */
        ret = -1; /* 继续回收剩余资源。 */
    }
    if (MAP_FAILED != base && 0 > munmap(base, (size_t)dumb.size)) { /* 解除 CPU 到显示缓冲的映射。 */
        perror("munmap DRM"); /* 报告映射清理错误。 */
        ret = -1; /* 继续释放设备。 */
    }
    destroy.handle = dumb.handle; /* 准备销毁分配的驱动对象。 */
    if (0 != destroy.handle && 0 > drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy)) { /* 没有句柄时跳过销毁。 */
        perror("DRM_IOCTL_MODE_DESTROY_DUMB"); /* 报告驱动清理失败。 */
        ret = -1; /* 保留清理结果。 */
    }
    if (NULL != connector) /* 只有实际取得连接器才释放。 */
        drmModeFreeConnector(connector); /* 同时释放其模式列表。 */
    if (NULL != resources) /* 资源查询可能尚未完成。 */
        drmModeFreeResources(resources); /* 释放已经分配的驱动资源列表。 */
    if (0 > close(fd)) { /* 关闭本次测试取得的设备及 DRM 控制权。 */
        perror("close DRM"); /* 保留关闭故障。 */
        ret = -1; /* 将失败传给命令行。 */
    }
    return ret; /* 返回输出或清理状态。 */
}
