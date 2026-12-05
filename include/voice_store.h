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
int voice_store_open(struct voice_store *store, const char *root); /* 建立或打开录音根下的本地语音库。 */
void voice_store_close(struct voice_store *store); /* 释放数据库与文件锁。 */
int voice_prepare(sqlite3 *db, sqlite3_stmt **stmt, const char *sql); /* 编译语句并保留具体数据库错误。 */
int voice_done(sqlite3_stmt *stmt); /* 完成一次写入并释放语句。 */
int voice_sql(sqlite3 *db, const char *sql); /* 执行固定的建表或事务命令。 */
int voice_enroll_begin(struct voice_store *store, const char *device, int slot, int person,
                       char *dir, size_t size, sqlite3_int64 *key); /* 先持久化本机登记，再允许发确认。 */
int voice_enroll_receipt(struct voice_store *store, sqlite3_int64 key, uint32_t boot,
                        uint32_t session, int result, int saved, int complete); /* 关联设备终态与本机样本。 */
int voice_set_name(struct voice_store *store, int id, const char *name); /* 不改变已有录音所用的人物编号。 */
#endif
