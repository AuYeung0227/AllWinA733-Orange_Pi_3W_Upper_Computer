#ifndef ENV_CHECK_H
#define ENV_CHECK_H

/* 只读检查 Linux 环境，返回 0 表示基础信息查询完成，-1 表示查询失败。 */
/* 作用  执行接收端的只读环境检查。
 * 输入  用于空间检查的存储路径 storage_path。
 * 输出  显示板型、系统、存储及蓝牙信息，正常返回 0，错误返回 -1。 */
int env_check(const char *storage_path);

#endif
