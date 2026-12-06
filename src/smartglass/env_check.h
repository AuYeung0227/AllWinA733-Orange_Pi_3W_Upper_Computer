#ifndef ENV_CHECK_H
#define ENV_CHECK_H

/* 只读检查 Linux 环境，返回 0 表示基础信息查询完成，-1 表示查询失败。 */
int env_check(const char *storage_path);

#endif
