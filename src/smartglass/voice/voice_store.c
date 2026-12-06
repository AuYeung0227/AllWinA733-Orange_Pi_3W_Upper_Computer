#include "voice_store.h" /* 数据库与本地目录共用的入口。 */
#include <errno.h> /* 普通文件操作保留系统错误原因。 */
#include <stdio.h> /* 路径和诊断信息。 */
#include <stdlib.h> /* 创建独立登记工作目录。 */
#include <string.h> /* 检查名字和路径长度。 */
#include <sys/stat.h> /* 创建私有目录并核验目录属性。 */
#include <unistd.h> /* 在登记尚未开始时移除空目录。 */

/* 作用  执行建表、事务等固定 SQL。
 * 输入  SQLite 连接及 SQL 文本。
 * 输出  执行成功返回 0，失败返回 -1。 */
int voice_sql(sqlite3 *db, const char *sql)
{
    if (SQLITE_OK == sqlite3_exec(db, sql, NULL, NULL, NULL)) /* 固定语句执行成功。 */
        return 0; /* 可以进入事务的下一步。 */
    fprintf(stderr, "语音库：%s\n", sqlite3_errmsg(db)); /* 保留约束、磁盘满或锁冲突的原因。 */
    return -1; /* 调用者负责回滚已开启的事务。 */
}

/* 作用  编译带参数的 SQLite 语句。
 * 输入  数据库连接、语句输出地址及 SQL 文本。
 * 输出  成功交付待绑定的语句并返回 0，失败返回 -1。 */
int voice_prepare(sqlite3 *db, sqlite3_stmt **stmt, const char *sql)
{
    if (SQLITE_OK == sqlite3_prepare_v2(db, sql, -1, stmt, NULL)) /* 输入值由调用者逐个绑定。 */
        return 0; /* 语句由调用者持有。 */
    fprintf(stderr, "语音库：%s\n", sqlite3_errmsg(db)); /* SQL 与文件版本不匹配时便于定位。 */
    return -1; /* 没有可用语句。 */
}

/* 作用  执行一次写语句并归还语句对象。
 * 输入  已绑定参数的 SQLite 语句。
 * 输出  执行到 SQLITE_DONE 返回 0，否则返回 -1，语句在本函数释放。 */
int voice_done(sqlite3_stmt *stmt)
{
    int rc = sqlite3_step(stmt); /* 执行参数已经绑定的写入。 */
    if (SQLITE_DONE != rc) /* 写入失败时先记录原因。 */
        fprintf(stderr, "语音库：%s\n", sqlite3_errmsg(sqlite3_db_handle(stmt))); /* finalize 后语句已失效。 */
    sqlite3_finalize(stmt); /* 任何路径均结束本条语句。 */
    return SQLITE_DONE == rc ? 0 : -1; /* 区分完成与写入失败。 */
}

/* 作用  打开或初始化本机录音根中的声纹数据库。
 * 输入  待填充的库结构和录音根路径。
 * 输出  成功返回 0 并填入连接与目录，失败返回 -1。 */
int voice_store_open(struct voice_store *s, const char *root)
{
    char path[PATH_MAX]; /* SQLite 主文件全路径。 */
    struct stat st; /* 拒绝将私有人物数据写入符号链接。 */
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOFOLLOW; /* 只通过真实本地文件打开。 */
    memset(s, 0, sizeof(*s)); /* 即使中途失败也允许安全关闭。 */
    if (!root || !*root || (int)sizeof(s->dir) <= snprintf(s->dir, sizeof(s->dir), "%s/.voicehub", root) ||
        (int)sizeof(path) <= snprintf(path, sizeof(path), "%s/index.sqlite", s->dir)) { /* 在落盘前检查路径。 */
        errno = ENAMETOOLONG; /* 对命令行给出明确失败。 */
        return -1; /* 没有创建登记文件。 */
    }
    if (mkdir(root, 0700) && EEXIST != errno) /* 首次启动可创建普通录音根目录。 */
        return -1; /* 上级目录应已存在。 */
    if (mkdir(s->dir, 0700) && EEXIST != errno) /* 人物、样本和索引均保存在此私有目录。 */
        return -1; /* 创建失败时不继续打开数据库。 */
    if (lstat(s->dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077)) { /* 仅接受本账号的私有目录。 */
        errno = EACCES; /* 提示检查目录所有者与权限。 */
        return -1; /* 不向不可信目录写入。 */
    }
    if (SQLITE_OK != sqlite3_open_v2(path, &s->db, flags, NULL)) /* 初始化 SQLite 连接。 */
        goto fail; /* 即使打开失败也需释放返回的句柄。 */
    sqlite3_busy_timeout(s->db, 3000); /* 屏幕和单任务分析器短暂同时访问时允许等待。 */
    if (voice_sql(s->db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;"
        "CREATE TABLE IF NOT EXISTS people(id INTEGER PRIMARY KEY AUTOINCREMENT,name TEXT);"
        "CREATE TABLE IF NOT EXISTS enrollment(id INTEGER PRIMARY KEY,person INTEGER NOT NULL REFERENCES people(id),"
        "device TEXT NOT NULL,slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 4),dir TEXT NOT NULL UNIQUE,"
        "boot INTEGER,sess INTEGER,host INTEGER,result INTEGER,state TEXT NOT NULL DEFAULT 'pending',created INTEGER NOT NULL DEFAULT(unixepoch()));"
        "CREATE UNIQUE INDEX IF NOT EXISTS device_session ON enrollment(device,boot,sess) WHERE sess IS NOT NULL AND sess<>0;"
        "CREATE TABLE IF NOT EXISTS slots(device TEXT,slot INTEGER,person INTEGER REFERENCES people(id),"
        "enroll INTEGER REFERENCES enrollment(id),PRIMARY KEY(device,slot));"
        "CREATE TABLE IF NOT EXISTS rejected(enroll INTEGER REFERENCES enrollment(id),model TEXT NOT NULL,PRIMARY KEY(enroll,model));"
        "CREATE TABLE IF NOT EXISTS voices(enroll INTEGER REFERENCES enrollment(id),model TEXT NOT NULL,"
        "vector BLOB NOT NULL,PRIMARY KEY(enroll,model));")) /* 文件和数据结构可在重启后继续使用。 */
        goto fail; /* 建表失败不能开始登记。 */
    return 0; /* 可开始短事务。 */
fail:
    fprintf(stderr, "打开语音库失败：%s\n", s->db ? sqlite3_errmsg(s->db) : "分配失败"); /* 保留数据库原因。 */
    voice_store_close(s); /* 关闭已创建的句柄。 */
    return -1; /* 不返回部分可用的库。 */
}

/* 作用  结束人物库连接。
 * 输入  库结构。
 * 输出  关闭连接并清理状态，无返回值。 */
void voice_store_close(struct voice_store *s)
{
    if (s->db) /* 打开失败时也可能持有连接。 */
        sqlite3_close(s->db); /* 所有语句由各自函数先释放。 */
    s->db = NULL; /* 防止重复关闭。 */
}

/* 作用  为一次声纹登记创建目录并写入请求。
 * 输入  声纹库、眼镜标识、槽位、人物编号、目录缓冲及容量、请求号输出地址。
 * 输出  成功写回新目录和请求号并返回 0，失败返回 -1。 */
int voice_enroll_begin(struct voice_store *s, const char *device, int slot, int person,
                       char *dir, size_t size, sqlite3_int64 *key)
{
    sqlite3_stmt *q = NULL; /* 一条准备登记的参数化语句。 */
    if (slot < 1 || slot > 4 || person < 0 || !device || !*device ||
        snprintf(dir, size, "%s/enroll-XXXXXX", s->dir) >= (int)size) /* 先验证人员和目录边界。 */
        return -1; /* 无效请求不会改变库。 */
    if (!mkdtemp(dir)) /* 一个请求使用一个私有目录，重试不会覆盖原音。 */
        return -1; /* 准备失败不能给眼镜确认。 */
    if (voice_sql(s->db, "BEGIN IMMEDIATE")) /* 人物编号和登记会话同时提交。 */
        goto empty; /* 没有事务可以回滚。 */
    if (!person) { /* 新登记人员分配永久编号。 */
        if (voice_sql(s->db, "INSERT INTO people DEFAULT VALUES")) /* SQLite 持久化分配编号。 */
            goto rollback; /* 保持人物和登记一致。 */
        person = (int)sqlite3_last_insert_rowid(s->db); /* 同一连接的最近一次人物写入。 */
    }
    if (voice_prepare(s->db, &q, "INSERT INTO enrollment(person,device,slot,dir) VALUES(?,?,?,?)")) /* 已有人物通过外键核验。 */
        goto rollback; /* 尚未建立登记。 */
    sqlite3_bind_int(q, 1, person); /* 人物号独立于设备槽号。 */
    sqlite3_bind_text(q, 2, device, -1, SQLITE_TRANSIENT); /* 同一设备的状态单独核对。 */
    sqlite3_bind_int(q, 3, slot); /* 明确本次占用的眼镜槽位。 */
    sqlite3_bind_text(q, 4, dir, -1, SQLITE_TRANSIENT); /* 关联私有样本目录。 */
    if (voice_done(q)) /* 未持久化时禁止启动采集。 */
        goto rollback; /* 撤回已分配的人物。 */
    *key = sqlite3_last_insert_rowid(s->db); /* 后续终态只修改这次登记。 */
    if (!voice_sql(s->db,"COMMIT")) /* 数据库确认后才允许给眼镜发 READY。 */
        return 0; /* 目录和请求可以在重启后找到。 */
rollback:
    voice_sql(s->db,"ROLLBACK"); /* 撤回未完成的组合写入。 */
empty:
    rmdir(dir); /* 只清理本次刚创建的空目录。 */
    return -1; /* 上层报告尚未开始登记。 */
}

/* 作用  将眼镜登记结果与本机接收完整性关联。
 * 输入  库、请求号、启动号、会话号、设备结果、已保存和本地完整标志。
 * 输出  成功记录本次登记结果返回 0，写库失败返回 -1。 */
int voice_enroll_receipt(struct voice_store *s, sqlite3_int64 key, uint32_t boot,
                         uint32_t session, int result, int saved, int complete)
{
    sqlite3_stmt *q = NULL; /* 终态和活动槽映射共用一个事务。 */
    const char *state = complete && saved == 1 && !result ? "sample" : saved == 0 ? "failed" : "uncertain"; /* 区分可提取、明确失败和需要核对。 */
    if (voice_sql(s->db,"BEGIN IMMEDIATE")) /* 防止同行并发登记写乱映射。 */
        return -1; /* 没有取得写事务。 */
    if (voice_prepare(s->db,&q,"UPDATE enrollment SET boot=?,sess=?,result=?,state=? WHERE id=? AND state IN ('pending','uncertain')")) /* 已经生效的回执不重复处理。 */
        goto rollback; /* 保持旧记录。 */
    sqlite3_bind_int64(q,1,boot); /* 对照眼镜启动代号。 */
    sqlite3_bind_int64(q,2,session); /* 会话号配合启动代号使用。 */
    sqlite3_bind_int(q,3,result); /* 保留固件真实结果。 */
    sqlite3_bind_text(q,4,state,-1,SQLITE_STATIC); /* 准备提取或标为失败。 */
    sqlite3_bind_int64(q,5,key); /* 限制本机登记条目。 */
    if (voice_done(q)) /* 外键或设备会话冲突均不发布。 */
        goto rollback; /* 恢复原来的活动映射。 */
    if (sqlite3_changes(s->db) && saved != 0) { /* 眼镜可能已写槽时，旧映射不能继续冒用。 */
        if (voice_prepare(s->db,&q,"INSERT INTO slots(device,slot,enroll,person) SELECT device,slot,id,NULL FROM enrollment WHERE id=? "
                          "ON CONFLICT(device,slot) DO UPDATE SET enroll=excluded.enroll,person=NULL WHERE slots.enroll<=excluded.enroll")) /* 旧延迟回执不能覆盖较新登记。 */
            goto rollback; /* 重试时仍可核对。 */
        sqlite3_bind_int64(q,1,key); /* 使用这次会话的设备和槽。 */
        if (voice_done(q)) /* 新样本提取成功后再建立人物对应。 */
            goto rollback; /* 不留下半个状态。 */
    }
    if (!voice_sql(s->db,"COMMIT")) /* 同时发布终态与槽位变更。 */
        return 0; /* 界面现在可以重读。 */
rollback:
    voice_sql(s->db,"ROLLBACK"); /* 放弃本次写入。 */
    return -1; /* 保留可恢复状态。 */
}

/* 作用  更新人物编号对应的显示名。
 * 输入  声纹库、人物编号及新名称。
 * 输出  恰好更新一项返回 0，编号或写入无效返回 -1。 */
int voice_set_name(struct voice_store *s, int id, const char *name)
{
    sqlite3_stmt *q = NULL; /* 用户输入始终作为绑定值。 */
    if (id < 1 || !name || !*name || strlen(name)>96 || voice_prepare(s->db,&q,"UPDATE people SET name=? WHERE id=?")) /* 限制屏幕显示名长度。 */
        return -1; /* 非法姓名或索引不可用。 */
    sqlite3_bind_text(q,1,name,-1,SQLITE_TRANSIENT); /* 保留 UTF-8 姓名。 */
    sqlite3_bind_int(q,2,id); /* 仅修改这位人物的称呼。 */
    if (voice_done(q)) /* 写入并释放语句。 */
        return -1; /* 名称未保存。 */
    return sqlite3_changes(s->db)==1 ? 0 : -1; /* 让无此编号的输入明确失败。 */
}
