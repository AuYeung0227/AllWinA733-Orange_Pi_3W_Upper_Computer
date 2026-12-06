#ifndef VOICE_STORE_H
#define VOICE_STORE_H
#include <limits.h> /* 本机路径长度上限。 */
#include <stddef.h> /* 路径缓冲容量使用 size_t。 */
#include <stdint.h> /* 登记会话与模型使用固定宽度类型。 */
#include <sqlite3.h> /* 文件索引或登记操作均使用带绑定参数的 SQLite 语句。 */

struct voice_store {
    sqlite3 *db; /* 当前进程独占此连接。 */
    char dir[PATH_MAX]; /* 只允许本机账户访问的登记和索引目录。 */
};
/* 作用  打开或初始化本机录音根中的声纹数据库。
 * 输入  待填充的库结构和录音根路径。
 * 输出  成功返回 0 并填入连接与目录，失败返回 -1。 */
int voice_store_open(struct voice_store *store, const char *root); /* 建立或打开录音根下的本地语音库。 */
/* 作用  结束人物库连接。
 * 输入  库结构。
 * 输出  关闭连接并清理状态，无返回值。 */
void voice_store_close(struct voice_store *store); /* 释放数据库与文件锁。 */
/* 作用  编译带参数的 SQLite 语句。
 * 输入  数据库连接、语句输出地址及 SQL 文本。
 * 输出  成功交付待绑定的语句并返回 0，失败返回 -1。 */
int voice_prepare(sqlite3 *db, sqlite3_stmt **stmt, const char *sql); /* 编译语句并保留具体数据库错误。 */
/* 作用  执行一次写语句并归还语句对象。
 * 输入  已绑定参数的 SQLite 语句。
 * 输出  执行到 SQLITE_DONE 返回 0，否则返回 -1，语句在本函数释放。 */
int voice_done(sqlite3_stmt *stmt); /* 完成一次写入并释放语句。 */
/* 作用  执行建表、事务等固定 SQL。
 * 输入  SQLite 连接及 SQL 文本。
 * 输出  执行成功返回 0，失败返回 -1。 */
int voice_sql(sqlite3 *db, const char *sql); /* 执行固定的建表或事务命令。 */
/* 作用  为一次声纹登记创建目录并写入请求。
 * 输入  声纹库、眼镜标识、槽位、人物编号、目录缓冲及容量、请求号输出地址。
 * 输出  成功写回新目录和请求号并返回 0，失败返回 -1。 */
int voice_enroll_begin(struct voice_store *store, const char *device, int slot, int person,
                       char *dir, size_t size, sqlite3_int64 *key); /* 先持久化本机登记，再允许发确认。 */
/* 作用  将眼镜登记结果与本机接收完整性关联。
 * 输入  库、请求号、启动号、会话号、设备结果、已保存和本地完整标志。
 * 输出  成功记录本次登记结果返回 0，写库失败返回 -1。 */
int voice_enroll_receipt(struct voice_store *store, sqlite3_int64 key, uint32_t boot,
                        uint32_t session, int result, int saved, int complete); /* 关联设备终态与本机样本。 */
/* 作用  更新人物编号对应的显示名。
 * 输入  声纹库、人物编号及新名称。
 * 输出  恰好更新一项返回 0，编号或写入无效返回 -1。 */
int voice_set_name(struct voice_store *store, int id, const char *name); /* 不改变已有录音所用的人物编号。 */
#endif
