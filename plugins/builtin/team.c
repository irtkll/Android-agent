/* agent.team：多代理团队的身份、通信、任务、角色与治理原语。
 *
 * 团队不规定工作流、不设预算约束、不做审批；插件只维护身份根事实
 * （成员 ID/handle/ECDSA 密钥）、通信日志、任务板、角色声明、共享笔记、
 * 提议/投票与资源声明，让 AI 成员自由分层、协作、选举管理者。
 * 每个成员是一个独立 session.runtime 会话；团队会话标记为内部，不刷
 * 主界面聊天流，回合完成通过 AG_RUNTIME_SESSION_TURN_END_EVENT 通知本
 * 插件；team_* 工具通过 runtime-tools 多提供者只注入给团队成员。 */
#define _GNU_SOURCE 1
#include "agent/kernel.h"
#include "agent/prompt.h"
#include "agent/runtime.h"
#include "agent/runtime_tools.h"
#include "agent/session_runtime.h"
#include "agent/workspace.h"
#include "tool_common.h"
#include "ptrvec.h"
#include "yyjson.h"

#include "mbedtls/base64.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define 团队ID最大 48
#define 成员ID最大 32
#define handle最大 64
#define 会话标识最大 128
#define 签名字节 1024
#define 消息正文上限 (64u * 1024u)
#define 调度队列上限 1024
#define 服务调用超时毫秒 30000

typedef struct 插件状态 插件状态;
typedef struct 团队成员 团队成员;
typedef struct 团队消息 团队消息;
typedef struct 团队任务 团队任务;
typedef struct 团队角色 团队角色;
typedef struct 团队提议 团队提议;
typedef struct 团队投票 团队投票;
typedef struct 团队声明 团队声明;
typedef struct 团队笔记 团队笔记;
typedef struct 团队 团队;
typedef struct 工作区团队 工作区团队;
typedef struct 调度任务 调度任务;

struct 团队成员 {
    char id[成员ID最大];
    char handle[handle最大];
    char *session;
    char *session_path;
    char *parent;
    char *role;
    char *profile;
    char *brief;
    char pubkey[1024];
    char privkey[1024];
    char fingerprint[65];
    uint64_t read_seq;
    uint64_t last_wake_seq;
    bool 内部;
    /* 以下只在内存里使用 */
    bool 运行中;
    bool 排队唤醒;
};

struct 团队消息 {
    uint64_t seq;
    char from[成员ID最大];
    char *to;
    char *kind;
    char *reply_to;
    char *body;
    int64_t created_ms;
    char sig[签名字节];
};

struct 团队任务 {
    char id[40];
    char *title;
    char *brief;
    char *status;
    char *owner;
    char *parent_task;
    char *created_by;
    char *updated_by;
    char *note;
    char *paths;
    int64_t created_ms;
    int64_t updated_ms;
    char sig[签名字节];
};

struct 团队角色 {
    char id[32];
    char *member;
    char *name;
    char *scope;
    char *parent;
    int64_t created_ms;
    char sig[签名字节];
};

struct 团队投票 {
    char *member;
    char *choice;
    char *reason;
    int64_t ms;
};

struct 团队提议 {
    char id[32];
    char *title;
    char *body;
    char *kind;
    char *created_by;
    char **options;
    size_t option_count;
    int64_t created_ms;
    ag_ptrvec votes;
    char sig[签名字节];
};

struct 团队声明 {
    char *resource;
    char *kind;
    char *owner;
    uint64_t epoch;
    int64_t until_ms;
    char *note;
    int64_t updated_ms;
    char sig[签名字节];
};

struct 团队笔记 {
    char *key;
    char *kind;
    char *body;
    char *by;
    int64_t updated_ms;
    char sig[签名字节];
};

struct 团队 {
    char *id;
    char *工作区;
    char *目录;
    char *goal;
    uint64_t next_seq;
    uint64_t next_member;
    uint64_t next_task;
    uint64_t next_role;
    uint64_t next_proposal;
    ag_ptrvec members;
    ag_ptrvec messages;
    ag_ptrvec tasks;
    ag_ptrvec roles;
    ag_ptrvec proposals;
    ag_ptrvec claims;
    ag_ptrvec notes;
};

struct 工作区团队 {
    char *工作区;
    ag_ptrvec 团队列表;
    bool 已加载;
};

typedef enum 调度类型 {
    调度_创建并启动 = 0,
    调度_唤醒 = 1,
} 调度类型;

struct 调度任务 {
    调度类型 类型;
    char *工作区;
    char *团队;
    char *成员;
    char *会话;
    char *路径;
    char *档案;
    char *文本;
    bool 内部;
    struct 调度任务 *下一个;
};

struct 插件状态 {
    ag_context 上下文;
    pthread_mutex_t 锁;
    ag_ptrvec 工作区列表;
    pthread_mutex_t 队列锁;
    pthread_cond_t 队列条件;
    调度任务 *队列头;
    调度任务 *队列尾;
    size_t 队列数量;
    pthread_t 工作线程;
    bool 线程已启动;
    bool 停止;
    ag_runtime_tools_binding 接口;
};

/* ------------------------------------------------------------------ */
/* JSON / 字符串小工具                                                 */
/* ------------------------------------------------------------------ */

static const char *串值(yyjson_val *对象, const char *键)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_str(值) ? yyjson_get_str(值) : "";
}


static int64_t 整值(yyjson_val *对象, const char *键, int64_t 默认)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (yyjson_is_sint(值)) {
        return yyjson_get_sint(值);
    }
    if (yyjson_is_uint(值)) {
        return (int64_t)yyjson_get_uint(值);
    }
    return 默认;
}

static uint64_t 无符号值(yyjson_val *对象, const char *键, uint64_t 默认)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    if (yyjson_is_uint(值)) {
        return yyjson_get_uint(值);
    }
    if (yyjson_is_sint(值) && yyjson_get_sint(值) >= 0) {
        return (uint64_t)yyjson_get_sint(值);
    }
    return 默认;
}

static bool 布值(yyjson_val *对象, const char *键, bool 默认)
{
    yyjson_val *值 = yyjson_obj_get(对象, 键);
    return yyjson_is_bool(值) ? yyjson_get_bool(值) : 默认;
}

static void 加串(yyjson_mut_doc *文档, yyjson_mut_val *对象,
                 const char *键, const char *值)
{
    yyjson_mut_obj_add_strcpy(文档, 对象, 键, 值 ? 值 : "");
}

static char *写出JSON(yyjson_mut_doc *文档)
{
    if (!文档) {
        return NULL;
    }
    char *文本 = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, NULL);
    yyjson_mut_doc_free(文档);
    return 文本;
}

static int 设置工具JSON(ag_tool_output *输出, yyjson_mut_doc *文档)
{
    char *文本 = 写出JSON(文档);
    if (!文本) {
        设置错误(NULL, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    输出->文本 = 文本;
    输出->是错误 = false;
    return AG_OK;
}

static bool 合法团队标识(const char *id)
{
    if (!id || !*id) {
        return false;
    }
    size_t 长度 = strlen(id);
    if (长度 >= 团队ID最大) {
        return false;
    }
    for (const char *p = id; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' ||
              *p == '.')) {
            return false;
        }
    }
    return id[0] != '.';
}

static bool 合法会话标识(const char *id)
{
    if (!id || !*id) {
        return false;
    }
    size_t 长度 = strlen(id);
    if (长度 < 7 || 长度 >= 会话标识最大 ||
        strcmp(id + 长度 - 6, ".jsonl") != 0) {
        return false;
    }
    for (const char *p = id; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '-' ||
              *p == '_')) {
            return false;
        }
    }
    return true;
}

static void 规范化工作区(const char *工作区, char *输出, size_t 容量)
{
    if (!工作区 || !*工作区) {
        工作区 = ".";
    }
    char 绝对[PATH_MAX];
    if (realpath(工作区, 绝对)) {
        复制字符串(输出, 绝对, 容量);
    } else {
        复制字符串(输出, 工作区, 容量);
    }
}

/* ------------------------------------------------------------------ */
/* 成员密钥与签名（mbedTLS ECDSA P-256）                              */
/* ------------------------------------------------------------------ */

typedef struct 随机源 {
    mbedtls_entropy_context 熵;
    mbedtls_ctr_drbg_context 随机;
    bool 就绪;
} 随机源;

static bool 随机源初始化(随机源 *源)
{
    mbedtls_entropy_init(&源->熵);
    mbedtls_ctr_drbg_init(&源->随机);
    static const unsigned char 个性[] = "agent.team.identity";
    int 结果 = mbedtls_ctr_drbg_seed(
        &源->随机, mbedtls_entropy_func, &源->熵, 个性, sizeof(个性) - 1);
    源->就绪 = 结果 == 0;
    return 源->就绪;
}

static void 随机源释放(随机源 *源)
{
    mbedtls_ctr_drbg_free(&源->随机);
    mbedtls_entropy_free(&源->熵);
    memset(源, 0, sizeof(*源));
}

static void 计算指纹(const char *数据, char 输出[65])
{
    unsigned char 摘要[32];
    mbedtls_sha256((const unsigned char *)数据, strlen(数据), 摘要, 0);
    static const char 十六[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; i++) {
        输出[i * 2] = 十六[摘要[i] >> 4];
        输出[i * 2 + 1] = 十六[摘要[i] & 0x0F];
    }
    输出[64] = '\0';
}

static bool 生成成员密钥(char *公钥, size_t 公钥容量,
                        char *私钥, size_t 私钥容量)
{
    if (!公钥 || !私钥 || 公钥容量 == 0 || 私钥容量 == 0) {
        return false;
    }
    公钥[0] = '\0';
    私钥[0] = '\0';
    随机源 源;
    if (!随机源初始化(&源)) {
        return false;
    }
    bool 成功 = false;
    mbedtls_pk_context 上下文;
    mbedtls_pk_init(&上下文);
    if (mbedtls_pk_setup(&上下文,
                         mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0) {
        mbedtls_ecp_keypair *ec = mbedtls_pk_ec(上下文);
        if (ec &&
            mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, ec,
                                mbedtls_ctr_drbg_random,
                                &源.随机) == 0 &&
            mbedtls_pk_write_pubkey_pem(
                &上下文, (unsigned char *)公钥, 公钥容量) == 0 &&
            mbedtls_pk_write_key_pem(
                &上下文, (unsigned char *)私钥, 私钥容量) == 0) {
            成功 = true;
        }
    }
    mbedtls_pk_free(&上下文);
    随机源释放(&源);
    return 成功;
}

static char *成员签名(团队成员 *成员, const char *文本)
{
    if (!成员 || !成员->privkey[0] || !文本) {
        return NULL;
    }
    随机源 源;
    if (!随机源初始化(&源)) {
        return NULL;
    }
    mbedtls_pk_context 上下文;
    mbedtls_pk_init(&上下文);
    char *结果 = NULL;
    if (mbedtls_pk_parse_key(
            &上下文, (const unsigned char *)成员->privkey,
             strlen(成员->privkey) + 1, NULL, 0,
            mbedtls_ctr_drbg_random, &源.随机) == 0) {
        unsigned char 摘要[32];
        mbedtls_sha256((const unsigned char *)文本, strlen(文本), 摘要, 0);
        unsigned char 签名[128];
        size_t 签名长 = 0;
        if (mbedtls_pk_sign(&上下文, MBEDTLS_MD_SHA256, 摘要, 32,
                            签名, sizeof(签名), &签名长,
                            mbedtls_ctr_drbg_random, &源.随机) == 0) {
            unsigned char 编码[512];
            size_t 编码长 = 0;
            if (mbedtls_base64_encode(编码, sizeof(编码), &编码长,
                                      签名, 签名长) == 0) {
                结果 = 分配内存(编码长 + 1);
                if (结果) {
                    memcpy(结果, 编码, 编码长);
                    结果[编码长] = '\0';
                }
            }
        }
    }
    mbedtls_pk_free(&上下文);
    随机源释放(&源);
    return 结果;
}

static bool 成员验签(const 团队成员 *成员, const char *文本,
                    const char *签名编码)
{
    if (!成员 || !成员->pubkey[0] || !文本 || !签名编码 ||
        !*签名编码) {
        return false;
    }
    随机源 源;
    if (!随机源初始化(&源)) {
        return false;
    }
    unsigned char 签名[512];
    size_t 签名长 = 0;
    bool 成功 = false;
    if (mbedtls_base64_decode(签名, sizeof(签名), &签名长,
                              (const unsigned char *)签名编码,
                              strlen(签名编码)) == 0) {
        mbedtls_pk_context 上下文;
        mbedtls_pk_init(&上下文);
        if (mbedtls_pk_parse_public_key(
                &上下文, (const unsigned char *)成员->pubkey,
                strlen(成员->pubkey) + 1) == 0) {
            unsigned char 摘要[32];
            mbedtls_sha256((const unsigned char *)文本, strlen(文本),
                           摘要, 0);
            if (mbedtls_pk_verify(&上下文, MBEDTLS_MD_SHA256,
                                  摘要, 32, 签名, 签名长) == 0) {
                成功 = true;
            }
        }
        mbedtls_pk_free(&上下文);
    }
    随机源释放(&源);
    return 成功;
}

static char *构建签名文本(const char *团队ID, uint64_t seq,
                        const char *from, const char *to,
                        const char *kind, const char *reply,
                        const char *body);

static bool 成员消息验签(const 团队 *t, const 团队成员 *发送者,
                        const 团队消息 *消息)
{
    if (!t || !发送者 || !消息) {
        return false;
    }
    char *文本 = 构建签名文本(t->id, 消息->seq, 消息->from, 消息->to,
                           消息->kind, 消息->reply_to, 消息->body);
    bool 成功 = 文本 && 成员验签(发送者, 文本, 消息->sig);
    free(文本);
    return 成功;
}

/* ------------------------------------------------------------------ */
/* 结构释放                                                            */
/* ------------------------------------------------------------------ */

static void 释放团队成员(团队成员 *m)
{
    if (!m) {
        return;
    }
    free(m->session);
    free(m->session_path);
    free(m->parent);
    free(m->role);
    free(m->profile);
    free(m->brief);
    free(m);
}

static void 释放团队消息(团队消息 *m)
{
    if (!m) {
        return;
    }
    free(m->to);
    free(m->kind);
    free(m->reply_to);
    free(m->body);
    free(m);
}

static void 释放团队任务(团队任务 *t)
{
    if (!t) {
        return;
    }
    free(t->title);
    free(t->brief);
    free(t->status);
    free(t->owner);
    free(t->parent_task);
    free(t->created_by);
    free(t->updated_by);
    free(t->note);
    free(t->paths);
    free(t);
}

static void 释放团队角色(团队角色 *r)
{
    if (!r) {
        return;
    }
    free(r->member);
    free(r->name);
    free(r->scope);
    free(r->parent);
    free(r);
}

static void 释放团队投票(团队投票 *v)
{
    if (!v) {
        return;
    }
    free(v->member);
    free(v->choice);
    free(v->reason);
    free(v);
}

static void 释放团队提议(团队提议 *p)
{
    if (!p) {
        return;
    }
    free(p->title);
    free(p->body);
    free(p->kind);
    free(p->created_by);
    for (size_t i = 0; i < p->option_count; i++) {
        free(p->options[i]);
    }
    free(p->options);
    for (size_t i = 0; i < p->votes.长度; i++) {
        释放团队投票(p->votes.项目[i]);
    }
    释放指针向量(&p->votes);
    free(p);
}

static void 释放团队声明(团队声明 *c)
{
    if (!c) {
        return;
    }
    free(c->resource);
    free(c->kind);
    free(c->owner);
    free(c->note);
    free(c);
}

static void 释放团队笔记(团队笔记 *n)
{
    if (!n) {
        return;
    }
    free(n->key);
    free(n->kind);
    free(n->body);
    free(n->by);
    free(n);
}

static void 释放团队(团队 *t)
{
    if (!t) {
        return;
    }
    free(t->id);
    free(t->工作区);
    free(t->目录);
    free(t->goal);
    for (size_t i = 0; i < t->members.长度; i++) {
        释放团队成员(t->members.项目[i]);
    }
    for (size_t i = 0; i < t->messages.长度; i++) {
        释放团队消息(t->messages.项目[i]);
    }
    for (size_t i = 0; i < t->tasks.长度; i++) {
        释放团队任务(t->tasks.项目[i]);
    }
    for (size_t i = 0; i < t->roles.长度; i++) {
        释放团队角色(t->roles.项目[i]);
    }
    for (size_t i = 0; i < t->proposals.长度; i++) {
        释放团队提议(t->proposals.项目[i]);
    }
    for (size_t i = 0; i < t->claims.长度; i++) {
        释放团队声明(t->claims.项目[i]);
    }
    for (size_t i = 0; i < t->notes.长度; i++) {
        释放团队笔记(t->notes.项目[i]);
    }
    释放指针向量(&t->members);
    释放指针向量(&t->messages);
    释放指针向量(&t->tasks);
    释放指针向量(&t->roles);
    释放指针向量(&t->proposals);
    释放指针向量(&t->claims);
    释放指针向量(&t->notes);
    free(t);
}

static void 释放工作区团队(工作区团队 *w)
{
    if (!w) {
        return;
    }
    for (size_t i = 0; i < w->团队列表.长度; i++) {
        释放团队(w->团队列表.项目[i]);
    }
    释放指针向量(&w->团队列表);
    free(w->工作区);
    free(w);
}

static void 释放调度任务(调度任务 *j)
{
    if (!j) {
        return;
    }
    free(j->工作区);
    free(j->团队);
    free(j->成员);
    free(j->会话);
    free(j->路径);
    free(j->档案);
    free(j->文本);
    free(j);
}

/* ------------------------------------------------------------------ */
/* 团队状态序列化/加载                                                 */
/* ------------------------------------------------------------------ */

static void 加成员JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队成员 *m)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    加串(文档, 对象, "id", m->id);
    加串(文档, 对象, "handle", m->handle);
    加串(文档, 对象, "session", m->session);
    加串(文档, 对象, "path", m->session_path);
    加串(文档, 对象, "parent", m->parent);
    加串(文档, 对象, "role", m->role);
    加串(文档, 对象, "profile", m->profile);
    加串(文档, 对象, "brief", m->brief);
    加串(文档, 对象, "pubkey", m->pubkey);
    加串(文档, 对象, "privkey", m->privkey);
    加串(文档, 对象, "fingerprint", m->fingerprint);
    yyjson_mut_obj_add_uint(文档, 对象, "read_seq", m->read_seq);
    yyjson_mut_obj_add_bool(文档, 对象, "internal", m->内部);
    yyjson_mut_arr_add_val(数组, 对象);
}

/* 工具输出不能暴露成员私钥；私钥只落在 0600 的 state.json 里。 */
static void 加成员公开JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                          const 团队成员 *m)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    加串(文档, 对象, "id", m->id);
    加串(文档, 对象, "handle", m->handle);
    加串(文档, 对象, "session", m->session);
    加串(文档, 对象, "path", m->session_path);
    加串(文档, 对象, "parent", m->parent);
    加串(文档, 对象, "role", m->role);
    加串(文档, 对象, "profile", m->profile);
    加串(文档, 对象, "brief", m->brief);
    加串(文档, 对象, "pubkey", m->pubkey);
    加串(文档, 对象, "fingerprint", m->fingerprint);
    yyjson_mut_obj_add_bool(文档, 对象, "internal", m->内部);
    yyjson_mut_arr_add_val(数组, 对象);
}

static void 加消息JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队消息 *m)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_obj_add_uint(文档, 对象, "seq", m->seq);
    加串(文档, 对象, "from", m->from);
    加串(文档, 对象, "to", m->to);
    加串(文档, 对象, "kind", m->kind);
    加串(文档, 对象, "reply_to", m->reply_to);
    加串(文档, 对象, "body", m->body);
    yyjson_mut_obj_add_int(文档, 对象, "ms", m->created_ms);
    加串(文档, 对象, "sig", m->sig);
    yyjson_mut_arr_add_val(数组, 对象);
}

static void 加任务JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队任务 *t)
{
    bool 是数组 = yyjson_mut_is_arr(数组);
    yyjson_mut_val *对象 = 是数组 ? yyjson_mut_obj(文档) : 数组;
    加串(文档, 对象, "id", t->id);
    加串(文档, 对象, "title", t->title);
    加串(文档, 对象, "brief", t->brief);
    加串(文档, 对象, "status", t->status);
    加串(文档, 对象, "owner", t->owner);
    加串(文档, 对象, "parent", t->parent_task);
    加串(文档, 对象, "created_by", t->created_by);
    加串(文档, 对象, "updated_by", t->updated_by);
    加串(文档, 对象, "note", t->note);
    加串(文档, 对象, "paths", t->paths);
    yyjson_mut_obj_add_int(文档, 对象, "created_ms", t->created_ms);
    yyjson_mut_obj_add_int(文档, 对象, "updated_ms", t->updated_ms);
    加串(文档, 对象, "sig", t->sig);
    if (是数组) {
        yyjson_mut_arr_add_val(数组, 对象);
    }
}

static void 加角色JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队角色 *r)
{
    bool 是数组 = yyjson_mut_is_arr(数组);
    yyjson_mut_val *对象 = 是数组 ? yyjson_mut_obj(文档) : 数组;
    加串(文档, 对象, "id", r->id);
    加串(文档, 对象, "member", r->member);
    加串(文档, 对象, "name", r->name);
    加串(文档, 对象, "scope", r->scope);
    加串(文档, 对象, "parent", r->parent);
    yyjson_mut_obj_add_int(文档, 对象, "created_ms", r->created_ms);
    加串(文档, 对象, "sig", r->sig);
    if (是数组) {
        yyjson_mut_arr_add_val(数组, 对象);
    }
}

static void 加提议JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队提议 *p)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    加串(文档, 对象, "id", p->id);
    加串(文档, 对象, "title", p->title);
    加串(文档, 对象, "body", p->body);
    加串(文档, 对象, "kind", p->kind);
    加串(文档, 对象, "created_by", p->created_by);
    加串(文档, 对象, "sig", p->sig);
    yyjson_mut_obj_add_int(文档, 对象, "created_ms", p->created_ms);
    yyjson_mut_val *选项 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < p->option_count; i++) {
        yyjson_mut_arr_add_strcpy(文档, 选项, p->options[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "options", 选项);
    yyjson_mut_val *投票 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < p->votes.长度; i++) {
        const 团队投票 *v = (const 团队投票 *)p->votes.项目[i];
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        加串(文档, 项, "member", v->member);
        加串(文档, 项, "choice", v->choice);
        加串(文档, 项, "reason", v->reason);
        yyjson_mut_obj_add_int(文档, 项, "ms", v->ms);
        yyjson_mut_arr_add_val(投票, 项);
    }
    yyjson_mut_obj_add_val(文档, 对象, "votes", 投票);
    yyjson_mut_arr_add_val(数组, 对象);
}

static void 加声明JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队声明 *c)
{
    bool 是数组 = yyjson_mut_is_arr(数组);
    yyjson_mut_val *对象 = 是数组 ? yyjson_mut_obj(文档) : 数组;
    加串(文档, 对象, "resource", c->resource);
    加串(文档, 对象, "kind", c->kind);
    加串(文档, 对象, "owner", c->owner);
    yyjson_mut_obj_add_uint(文档, 对象, "epoch", c->epoch);
    yyjson_mut_obj_add_int(文档, 对象, "until_ms", c->until_ms);
    加串(文档, 对象, "note", c->note);
    yyjson_mut_obj_add_int(文档, 对象, "updated_ms", c->updated_ms);
    加串(文档, 对象, "sig", c->sig);
    if (是数组) {
        yyjson_mut_arr_add_val(数组, 对象);
    }
}

static void 加笔记JSON(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队笔记 *n)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    加串(文档, 对象, "key", n->key);
    加串(文档, 对象, "kind", n->kind);
    加串(文档, 对象, "body", n->body);
    加串(文档, 对象, "by", n->by);
    yyjson_mut_obj_add_int(文档, 对象, "updated_ms", n->updated_ms);
    加串(文档, 对象, "sig", n->sig);
    yyjson_mut_arr_add_val(数组, 对象);
}

static bool 保存团队(团队 *t, ag_error *错误)
{
    if (!t || !t->目录 || !t->工作区) {
        设置错误(错误, AG_ERR_INVALID, "invalid team save request");
        return false;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    加串(文档, 根, "id", t->id);
    加串(文档, 根, "workspace", t->工作区);
    加串(文档, 根, "goal", t->goal);
    yyjson_mut_obj_add_uint(文档, 根, "next_seq", t->next_seq);
    yyjson_mut_obj_add_uint(文档, 根, "next_member", t->next_member);
    yyjson_mut_obj_add_uint(文档, 根, "next_task", t->next_task);
    yyjson_mut_obj_add_uint(文档, 根, "next_role", t->next_role);
    yyjson_mut_obj_add_uint(文档, 根, "next_proposal", t->next_proposal);
    yyjson_mut_val *成员数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->members.长度; i++) {
        加成员JSON(文档, 成员数组, (团队成员 *)t->members.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "members", 成员数组);
    yyjson_mut_val *消息数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->messages.长度; i++) {
        加消息JSON(文档, 消息数组, (团队消息 *)t->messages.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "messages", 消息数组);
    yyjson_mut_val *任务数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->tasks.长度; i++) {
        加任务JSON(文档, 任务数组, (团队任务 *)t->tasks.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "tasks", 任务数组);
    yyjson_mut_val *角色数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->roles.长度; i++) {
        加角色JSON(文档, 角色数组, (团队角色 *)t->roles.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "roles", 角色数组);
    yyjson_mut_val *提议数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->proposals.长度; i++) {
        加提议JSON(文档, 提议数组, (团队提议 *)t->proposals.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "proposals", 提议数组);
    yyjson_mut_val *声明数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->claims.长度; i++) {
        加声明JSON(文档, 声明数组, (团队声明 *)t->claims.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "claims", 声明数组);
    yyjson_mut_val *笔记数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->notes.长度; i++) {
        加笔记JSON(文档, 笔记数组, (团队笔记 *)t->notes.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 根, "notes", 笔记数组);
    char *文本 = 写出JSON(文档);
    if (!文本) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return false;
    }
    char 路径[PATH_MAX];
    if (snprintf(路径, sizeof(路径), "%s/state.json", t->目录) >=
        (int)sizeof(路径)) {
        free(文本);
        设置错误(错误, AG_ERR_LIMIT, "team state path too long");
        return false;
    }
    bool 成功 = 原子写文件(路径, 文本, strlen(文本), 错误);
    free(文本);
    if (成功) {
        (void)chmod(路径, 0600);
    }
    return 成功;
}

static 团队成员 *加载成员(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队成员 *m = 分配清零内存(1, sizeof(*m));
    if (!m) {
        return NULL;
    }
    复制字符串(m->id, 串值(值, "id"), sizeof(m->id));
    复制字符串(m->handle, 串值(值, "handle"), sizeof(m->handle));
    m->session = 复制文本(串值(值, "session"));
    m->session_path = 复制文本(串值(值, "path"));
    m->parent = 复制文本(串值(值, "parent"));
    m->role = 复制文本(串值(值, "role"));
    m->profile = 复制文本(串值(值, "profile"));
    m->brief = 复制文本(串值(值, "brief"));
    复制字符串(m->pubkey, 串值(值, "pubkey"), sizeof(m->pubkey));
    复制字符串(m->privkey, 串值(值, "privkey"), sizeof(m->privkey));
    复制字符串(m->fingerprint, 串值(值, "fingerprint"),
               sizeof(m->fingerprint));
    m->read_seq = 无符号值(值, "read_seq", 0);
    m->last_wake_seq = m->read_seq;
    m->内部 = 布值(值, "internal", false);
    if (!m->id[0] || !m->handle[0] || !m->session || !m->session[0] ||
        !m->parent || !m->role || !m->profile || !m->brief) {
        释放团队成员(m);
        return NULL;
    }
    return m;
}

static 团队消息 *加载消息(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队消息 *m = 分配清零内存(1, sizeof(*m));
    if (!m) {
        return NULL;
    }
    m->seq = 无符号值(值, "seq", 0);
    复制字符串(m->from, 串值(值, "from"), sizeof(m->from));
    m->to = 复制文本(串值(值, "to"));
    m->kind = 复制文本(串值(值, "kind"));
    m->reply_to = 复制文本(串值(值, "reply_to"));
    m->body = 复制文本(串值(值, "body"));
    m->created_ms = 整值(值, "ms", 0);
    复制字符串(m->sig, 串值(值, "sig"), sizeof(m->sig));
    if (!m->from[0] || !m->to || !m->kind || !m->reply_to || !m->body) {
        释放团队消息(m);
        return NULL;
    }
    return m;
}

static 团队任务 *加载任务(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队任务 *t = 分配清零内存(1, sizeof(*t));
    if (!t) {
        return NULL;
    }
    复制字符串(t->id, 串值(值, "id"), sizeof(t->id));
    t->title = 复制文本(串值(值, "title"));
    t->brief = 复制文本(串值(值, "brief"));
    t->status = 复制文本(串值(值, "status"));
    t->owner = 复制文本(串值(值, "owner"));
    t->parent_task = 复制文本(串值(值, "parent"));
    t->created_by = 复制文本(串值(值, "created_by"));
    t->updated_by = 复制文本(串值(值, "updated_by"));
    t->note = 复制文本(串值(值, "note"));
    t->paths = 复制文本(串值(值, "paths"));
    t->created_ms = 整值(值, "created_ms", 0);
    t->updated_ms = 整值(值, "updated_ms", 0);
    复制字符串(t->sig, 串值(值, "sig"), sizeof(t->sig));
    if (!t->id[0] || !t->title || !t->status || !t->owner ||
        !t->parent_task || !t->created_by || !t->updated_by ||
        !t->note || !t->paths) {
        释放团队任务(t);
        return NULL;
    }
    return t;
}

static 团队角色 *加载角色(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队角色 *r = 分配清零内存(1, sizeof(*r));
    if (!r) {
        return NULL;
    }
    复制字符串(r->id, 串值(值, "id"), sizeof(r->id));
    r->member = 复制文本(串值(值, "member"));
    r->name = 复制文本(串值(值, "name"));
    r->scope = 复制文本(串值(值, "scope"));
    r->parent = 复制文本(串值(值, "parent"));
    r->created_ms = 整值(值, "created_ms", 0);
    复制字符串(r->sig, 串值(值, "sig"), sizeof(r->sig));
    if (!r->id[0] || !r->member || !r->name || !r->scope || !r->parent) {
        释放团队角色(r);
        return NULL;
    }
    return r;
}

static 团队提议 *加载提议(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队提议 *p = 分配清零内存(1, sizeof(*p));
    if (!p) {
        return NULL;
    }
    初始化指针向量(&p->votes);
    复制字符串(p->id, 串值(值, "id"), sizeof(p->id));
    p->title = 复制文本(串值(值, "title"));
    p->body = 复制文本(串值(值, "body"));
    p->kind = 复制文本(串值(值, "kind"));
    p->created_by = 复制文本(串值(值, "created_by"));
    p->created_ms = 整值(值, "created_ms", 0);
    复制字符串(p->sig, 串值(值, "sig"), sizeof(p->sig));
    yyjson_val *选项 = yyjson_obj_get(值, "options");
    if (yyjson_is_arr(选项)) {
        size_t 数量 = yyjson_arr_size(选项);
        p->options = 分配清零内存(数量, sizeof(*p->options));
        if (p->options) {
            for (size_t i = 0; i < 数量; i++) {
                const char *串 = yyjson_get_str(
                    yyjson_arr_get(选项, i));
                p->options[i] = 复制文本(串 ? 串 : "");
                if (p->options[i]) {
                    p->option_count++;
                }
            }
        }
    }
    yyjson_val *投票 = yyjson_obj_get(值, "votes");
    if (yyjson_is_arr(投票)) {
        size_t 数量 = yyjson_arr_size(投票);
        for (size_t i = 0; i < 数量; i++) {
            yyjson_val *项 = yyjson_arr_get(投票, i);
            if (!yyjson_is_obj(项)) {
                continue;
            }
            团队投票 *v = 分配清零内存(1, sizeof(*v));
            if (!v) {
                continue;
            }
            v->member = 复制文本(串值(项, "member"));
            v->choice = 复制文本(串值(项, "choice"));
            v->reason = 复制文本(串值(项, "reason"));
            v->ms = 整值(项, "ms", 0);
            if (!v->member || !v->choice || !v->reason ||
                !压入指针向量(&p->votes, v)) {
                释放团队投票(v);
            }
        }
    }
    if (!p->id[0] || !p->title || !p->body || !p->kind ||
        !p->created_by || !p->options || p->option_count == 0) {
        释放团队提议(p);
        return NULL;
    }
    return p;
}

static 团队声明 *加载声明(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队声明 *c = 分配清零内存(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    c->resource = 复制文本(串值(值, "resource"));
    c->kind = 复制文本(串值(值, "kind"));
    c->owner = 复制文本(串值(值, "owner"));
    c->epoch = 无符号值(值, "epoch", 1);
    c->until_ms = 整值(值, "until_ms", 0);
    c->note = 复制文本(串值(值, "note"));
    c->updated_ms = 整值(值, "updated_ms", 0);
    复制字符串(c->sig, 串值(值, "sig"), sizeof(c->sig));
    if (!c->resource || !c->kind || !c->owner || !c->note) {
        释放团队声明(c);
        return NULL;
    }
    return c;
}

static 团队笔记 *加载笔记(yyjson_val *值)
{
    if (!yyjson_is_obj(值)) {
        return NULL;
    }
    团队笔记 *n = 分配清零内存(1, sizeof(*n));
    if (!n) {
        return NULL;
    }
    n->key = 复制文本(串值(值, "key"));
    n->kind = 复制文本(串值(值, "kind"));
    n->body = 复制文本(串值(值, "body"));
    n->by = 复制文本(串值(值, "by"));
    n->updated_ms = 整值(值, "updated_ms", 0);
    复制字符串(n->sig, 串值(值, "sig"), sizeof(n->sig));
    if (!n->key || !n->kind || !n->body || !n->by) {
        释放团队笔记(n);
        return NULL;
    }
    return n;
}

static 团队 *从JSON加载团队(const char *工作区, const char *目录,
                            const char *文本, size_t 长度)
{
    yyjson_doc *文档 = yyjson_read(文本, 长度, 0);
    if (!文档) {
        return NULL;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    if (!yyjson_is_obj(根)) {
        yyjson_doc_free(文档);
        return NULL;
    }
    团队 *t = 分配清零内存(1, sizeof(*t));
    if (!t) {
        yyjson_doc_free(文档);
        return NULL;
    }
    初始化指针向量(&t->members);
    初始化指针向量(&t->messages);
    初始化指针向量(&t->tasks);
    初始化指针向量(&t->roles);
    初始化指针向量(&t->proposals);
    初始化指针向量(&t->claims);
    初始化指针向量(&t->notes);
    t->id = 复制文本(串值(根, "id"));
    t->工作区 = 复制文本(工作区);
    t->目录 = 复制文本(目录);
    t->goal = 复制文本(串值(根, "goal"));
    t->next_seq = 无符号值(根, "next_seq", 1);
    if (t->next_seq == 0) {
        t->next_seq = 1;
    }
    t->next_member = 无符号值(根, "next_member", 1);
    t->next_task = 无符号值(根, "next_task", 1);
    t->next_role = 无符号值(根, "next_role", 1);
    t->next_proposal = 无符号值(根, "next_proposal", 1);
    yyjson_val *数组 = NULL;
    数组 = yyjson_obj_get(根, "members");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队成员 *m = 加载成员(yyjson_arr_get(数组, i));
            if (m) {
                压入指针向量(&t->members, m);
            }
        }
    }
    数组 = yyjson_obj_get(根, "messages");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队消息 *m = 加载消息(yyjson_arr_get(数组, i));
            if (m) {
                if (m->seq == 0) {
                    m->seq = t->next_seq++;
                }
                压入指针向量(&t->messages, m);
            }
        }
    }
    数组 = yyjson_obj_get(根, "tasks");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队任务 *v = 加载任务(yyjson_arr_get(数组, i));
            if (v) {
                压入指针向量(&t->tasks, v);
            }
        }
    }
    数组 = yyjson_obj_get(根, "roles");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队角色 *v = 加载角色(yyjson_arr_get(数组, i));
            if (v) {
                压入指针向量(&t->roles, v);
            }
        }
    }
    数组 = yyjson_obj_get(根, "proposals");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队提议 *v = 加载提议(yyjson_arr_get(数组, i));
            if (v) {
                压入指针向量(&t->proposals, v);
            }
        }
    }
    数组 = yyjson_obj_get(根, "claims");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队声明 *v = 加载声明(yyjson_arr_get(数组, i));
            if (v) {
                压入指针向量(&t->claims, v);
            }
        }
    }
    数组 = yyjson_obj_get(根, "notes");
    if (yyjson_is_arr(数组)) {
        for (size_t i = 0; i < yyjson_arr_size(数组); i++) {
            团队笔记 *v = 加载笔记(yyjson_arr_get(数组, i));
            if (v) {
                压入指针向量(&t->notes, v);
            }
        }
    }
    yyjson_doc_free(文档);
    if (!t->id || !t->id[0] || !t->工作区 || !t->目录 || !t->goal) {
        释放团队(t);
        return NULL;
    }
    return t;
}

/* ------------------------------------------------------------------ */
/* 工作区/团队查找（调用方必须持有 状态->锁）                          */
/* ------------------------------------------------------------------ */

static 工作区团队 *查找工作区条目(插件状态 *状态, const char *工作区)
{
    char 规范[PATH_MAX];
    规范化工作区(工作区, 规范, sizeof(规范));
    for (size_t i = 0; i < 状态->工作区列表.长度; i++) {
        工作区团队 *w = (工作区团队 *)状态->工作区列表.项目[i];
        if (strcmp(w->工作区, 规范) == 0) {
            return w;
        }
    }
    工作区团队 *w = 分配清零内存(1, sizeof(*w));
    if (!w) {
        return NULL;
    }
    w->工作区 = 复制文本(规范);
    初始化指针向量(&w->团队列表);
    if (!w->工作区 || !压入指针向量(&状态->工作区列表, w)) {
        释放工作区团队(w);
        return NULL;
    }
    return w;
}

static 团队 *查找团队锁定(工作区团队 *w, const char *id)
{
    if (!w || !id) {
        return NULL;
    }
    for (size_t i = 0; i < w->团队列表.长度; i++) {
        团队 *t = (团队 *)w->团队列表.项目[i];
        if (strcmp(t->id, id) == 0) {
            return t;
        }
    }
    return NULL;
}

static 团队 *加载团队目录(工作区团队 *w, const char *id)
{
    if (!w || !合法团队标识(id)) {
        return NULL;
    }
    char 目录[PATH_MAX];
    char 路径[PATH_MAX];
    if (snprintf(目录, sizeof(目录), "%s/.agent/teams/%s", w->工作区, id) >=
            (int)sizeof(目录) ||
        snprintf(路径, sizeof(路径), "%s/state.json", 目录) >=
            (int)sizeof(路径)) {
        return NULL;
    }
    if (!文件存在(路径)) {
        return NULL;
    }
    ag_buf 数据;
    初始化缓冲(&数据);
    ag_error 错误;
    清空错误(&错误);
    bool 成功 = 文件读取(路径, &数据, 64u * 1024u * 1024u, &错误);
    if (!成功) {
        释放缓冲(&数据);
        return NULL;
    }
    团队 *t = 从JSON加载团队(w->工作区, 目录,
                           数据.数据 ? 数据.数据 : "", 数据.长度);
    释放缓冲(&数据);
    if (t && !压入指针向量(&w->团队列表, t)) {
        释放团队(t);
        return NULL;
    }
    return t;
}

static 团队 *查找或加载团队锁定(工作区团队 *w, const char *id)
{
    团队 *t = 查找团队锁定(w, id);
    if (t) {
        return t;
    }
    return 加载团队目录(w, id);
}

static void 加载工作区团队(插件状态 *状态, 工作区团队 *w)
{
    if (!w || w->已加载) {
        return;
    }
    w->已加载 = true;
    char 目录[PATH_MAX];
    if (snprintf(目录, sizeof(目录), "%s/.agent/teams", w->工作区) >=
        (int)sizeof(目录)) {
        return;
    }
    DIR *目录流 = opendir(目录);
    if (!目录流) {
        return;
    }
    struct dirent *项 = NULL;
    while ((项 = readdir(目录流)) != NULL) {
        if (项->d_name[0] == '.' ||
            !合法团队标识(项->d_name)) {
            continue;
        }
        (void)加载团队目录(w, 项->d_name);
    }
    closedir(目录流);
    (void)状态;
}

static 团队成员 *查找成员按ID(团队 *t, const char *id)
{
    if (!t || !id) {
        return NULL;
    }
    for (size_t i = 0; i < t->members.长度; i++) {
        团队成员 *m = (团队成员 *)t->members.项目[i];
        if (strcmp(m->id, id) == 0) {
            return m;
        }
    }
    return NULL;
}

static 团队成员 *查找成员按handle(团队 *t, const char *handle)
{
    if (!t || !handle) {
        return NULL;
    }
    for (size_t i = 0; i < t->members.长度; i++) {
        团队成员 *m = (团队成员 *)t->members.项目[i];
        if (strcmp(m->handle, handle) == 0) {
            return m;
        }
    }
    return NULL;
}

static 团队成员 *查找成员按会话(团队 *t, const char *会话)
{
    if (!t || !会话) {
        return NULL;
    }
    for (size_t i = 0; i < t->members.长度; i++) {
        团队成员 *m = (团队成员 *)t->members.项目[i];
        if (m->session && strcmp(m->session, 会话) == 0) {
            return m;
        }
    }
    return NULL;
}

typedef struct 当前成员定位 {
    团队 *团队;
    团队成员 *成员;
} 当前成员定位;

static bool 定位当前成员(插件状态 *状态, const char *工作区,
                        const char *会话, 当前成员定位 *输出)
{
    if (输出) {
        输出->团队 = NULL;
        输出->成员 = NULL;
    }
    if (!状态 || !会话 || !*会话) {
        return false;
    }
    char 规范[PATH_MAX];
    规范化工作区(工作区, 规范, sizeof(规范));
    工作区团队 *w = 查找工作区条目(状态, 规范);
    if (!w) {
        return false;
    }
    加载工作区团队(状态, w);
    for (size_t i = 0; i < w->团队列表.长度; i++) {
        团队 *t = (团队 *)w->团队列表.项目[i];
        团队成员 *m = 查找成员按会话(t, 会话);
        if (m) {
            if (输出) {
                输出->团队 = t;
                输出->成员 = m;
            }
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* 事件格式化                                                          */
/* ------------------------------------------------------------------ */

static int 消息正文截断(char *输出, size_t 容量, const char *文本,
                        size_t 最大)
{
    if (!文本) {
        文本 = "";
    }
    size_t 长度 = strlen(文本);
    if (长度 > 最大) {
        长度 = 最大;
    }
    if (长度 >= 容量) {
        长度 = 容量 - 1;
    }
    memcpy(输出, 文本, 长度);
    输出[长度] = '\0';
    return (int)长度;
}

static char *构建签名文本(const char *团队ID, uint64_t seq,
                        const char *from, const char *to,
                        const char *kind, const char *reply,
                        const char *body)
{
    ag_buf b;
    初始化缓冲(&b);
    缓冲追加格式(&b, "team=%s|seq=%llu|from=%s|to=%s|kind=%s|reply=%s|body=",
                团队ID ? 团队ID : "", (unsigned long long)seq,
                 from ? from : "", to ? to : "", kind ? kind : "",
                 reply ? reply : "");
    缓冲追加字符串(&b, body ? body : "");
    return 取出缓冲(&b);
}

static char *构建记录签名文本(const char *前缀, const char *字段)
{
    ag_buf b;
    初始化缓冲(&b);
    缓冲追加字符串(&b, 前缀);
    缓冲追加字符串(&b, "|");
    缓冲追加字符串(&b, 字段 ? 字段 : "");
    return 取出缓冲(&b);
}

static bool 消息发给成员(const 团队 *t, const 团队消息 *m,
                        const 团队成员 *目标)
{
    if (!t || !m || !目标) {
        return false;
    }
    if (strcmp(m->to, "all") == 0) {
        return true;
    }
    if (strncmp(m->to, "member:", 7) == 0) {
        return strcmp(m->to + 7, 目标->id) == 0;
    }
    if (strncmp(m->to, "role:", 5) == 0) {
        const char *角色 = m->to + 5;
        for (size_t i = 0; i < t->roles.长度; i++) {
            const 团队角色 *r = (const 团队角色 *)t->roles.项目[i];
            if (strcmp(r->member, 目标->id) == 0 &&
                strcmp(r->name, 角色) == 0) {
                return true;
            }
        }
    }
    return false;
}



static size_t 成员未读数(const 团队 *t, const 团队成员 *m)
{
    size_t 数量 = 0;
    if (!t || !m) {
        return 0;
    }
    for (size_t i = 0; i < t->messages.长度; i++) {
        const 团队消息 *项 = (const 团队消息 *)t->messages.项目[i];
        if (项->seq <= m->read_seq || strcmp(项->from, m->id) == 0) {
            continue;
        }
        if (消息发给成员(t, 项, m)) {
            数量++;
        }
    }
    return 数量;
}

static int 比拼计数(const void *左, const void *右);

typedef struct 计数项 {
    const char *选项;
    size_t 票数;
} 计数项;

static int 比拼计数(const void *左, const void *右)
{
    const 计数项 *a = (const 计数项 *)左;
    const 计数项 *b = (const 计数项 *)右;
    if (a->票数 < b->票数) {
        return 1;
    }
    if (a->票数 > b->票数) {
        return -1;
    }
    return strcmp(a->选项, b->选项);
}

static int 提议计票(const 团队提议 *p, 计数项 **输出)
{
    if (输出) {
        *输出 = NULL;
    }
    if (!p || p->option_count == 0) {
        return 0;
    }
    计数项 *计数 = 分配清零内存(p->option_count, sizeof(*计数));
    if (!计数) {
        return -1;
    }
    for (size_t i = 0; i < p->option_count; i++) {
        计数[i].选项 = p->options[i];
    }
    for (size_t i = 0; i < p->votes.长度; i++) {
        const 团队投票 *v = (const 团队投票 *)p->votes.项目[i];
        for (size_t k = 0; k < p->option_count; k++) {
            if (strcmp(v->choice, p->options[k]) == 0) {
                计数[k].票数++;
                break;
            }
        }
    }
    if (p->option_count > 1) {
        qsort(计数, p->option_count, sizeof(*计数), 比拼计数);
    }
    if (输出) {
        *输出 = 计数;
    } else {
        free(计数);
    }
    return (int)p->option_count;
}

static const 团队提议 *最新选举提议(const 团队 *t)
{
    if (!t) {
        return NULL;
    }
    for (size_t 索引 = t->proposals.长度; 索引 > 0; 索引--) {
        const 团队提议 *p = (const 团队提议 *)t->proposals.项目[索引 - 1];
        if (p->kind && (strstr(p->kind, "elect") ||
                        strstr(p->kind, "leader") ||
                        strstr(p->kind, "coord"))) {
            return p;
        }
    }
    return NULL;
}

static char *选举领先者(const 团队 *t)
{
    const 团队提议 *p = 最新选举提议(t);
    if (!p) {
        return NULL;
    }
    计数项 *计数 = NULL;
    int 数量 = 提议计票(p, &计数);
    char *结果 = NULL;
    if (数量 > 0 && 计数 && 计数[0].票数 > 0 &&
        (数量 == 1 || 计数[0].票数 > 计数[1].票数)) {
        if (计数[0].票数 * 2 >= p->votes.长度 || p->votes.长度 == 0) {
            结果 = 复制文本(计数[0].选项);
        }
    }
    free(计数);
    return 结果;
}

static void 加任务输出(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队任务 *t)
{
    加任务JSON(文档, 数组, t);
}

static void 加提议输出(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                      const 团队提议 *p)
{
    加提议JSON(文档, 数组, p);
    yyjson_mut_val *最后 = NULL;
    if (yyjson_mut_arr_size(数组) > 0) {
        最后 = yyjson_mut_arr_get_last(数组);
    }
    if (!最后) {
        return;
    }
    计数项 *计数 = NULL;
    int 数量 = 提议计票(p, &计数);
    yyjson_mut_val *计票 = yyjson_mut_arr(文档);
    for (int i = 0; i < 数量; i++) {
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        加串(文档, 项, "choice", 计数[i].选项);
        yyjson_mut_obj_add_uint(文档, 项, "votes", 计数[i].票数);
        yyjson_mut_arr_add_val(计票, 项);
    }
    free(计数);
    yyjson_mut_obj_add_val(文档, 最后, "tally", 计票);
}

/* ------------------------------------------------------------------ */
/* 调度线程：唯一的同步 session.runtime 调用点                          */
/* ------------------------------------------------------------------ */

typedef struct 会话请求 {
    const char *工作区;
    const char *会话;
    const char *路径;
    const char *档案;
    const char *文本;
} 会话请求;

static int 确保会话回调(const ag_session_runtime_ops *操作, void *状态,
                      void *用户, ag_error *错误)
{
    会话请求 *请求 = (会话请求 *)用户;
    if (!操作 || !操作->确保会话) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session runtime unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->确保会话(状态, 请求->工作区, 请求->会话,
                          请求->路径, 错误);
}

static int 设置内部回调(const ag_session_runtime_ops *操作, void *状态,
                      void *用户, ag_error *错误)
{
    会话请求 *请求 = (会话请求 *)用户;
    if (!操作 || !操作->设置内部) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "internal sessions unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->设置内部(状态, 请求->工作区, 请求->会话, true, 错误);
}

static int 设置模型回调(const ag_session_runtime_ops *操作, void *状态,
                      void *用户, ag_error *错误)
{
    会话请求 *请求 = (会话请求 *)用户;
    if (!操作 || !操作->设置模型配置) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session model update unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->设置模型配置(状态, 请求->工作区, 请求->会话,
                              请求->档案, NULL, 错误);
}

static int 启动回合回调(const ag_session_runtime_ops *操作, void *状态,
                      void *用户, ag_error *错误)
{
    会话请求 *请求 = (会话请求 *)用户;
    if (!操作 || !操作->启动回合) {
        设置错误(错误, AG_ERR_UNSUPPORTED, "session start unavailable");
        return AG_ERR_UNSUPPORTED;
    }
    return 操作->启动回合(状态, 请求->工作区, 请求->会话,
                          请求->文本 ? 请求->文本 : "", NULL, 0, 错误);
}

static bool 入队调度(插件状态 *状态, 调度任务 *任务)
{
    if (!状态 || !任务) {
        释放调度任务(任务);
        return false;
    }
    pthread_mutex_lock(&状态->队列锁);
    if (状态->停止 || 状态->队列数量 >= 调度队列上限) {
        pthread_mutex_unlock(&状态->队列锁);
        释放调度任务(任务);
        return false;
    }
    if (状态->队列尾) {
        状态->队列尾->下一个 = 任务;
    } else {
        状态->队列头 = 任务;
    }
    状态->队列尾 = 任务;
    状态->队列数量++;
    pthread_cond_signal(&状态->队列条件);
    pthread_mutex_unlock(&状态->队列锁);
    return true;
}

static char *构建成员引导文本(const 团队 *t, const 团队成员 *m)
{
    ag_buf b;
    初始化缓冲(&b);
    缓冲追加格式(
        &b,
        "[TEAM %s] You are member %s (handle: %s) in team %s.\n"
        "Team goal: %s\n"
        "Your role: %s\n"
        "Your brief: %s\n"
        "You are an independent agent with your own session and memory. "
        "Use team_whoami, team_roster, team_inbox, team_say and the other "
        "team_* tools to coordinate with teammates freely. Other members' "
        "messages are not your own thoughts. You may organize, delegate, "
        "claim roles, propose and vote as you see fit; there is no fixed "
        "workflow or budget limit.",
        t->id, m->id, m->handle, t->id,
        t->goal && *t->goal ? t->goal : "",
        m->role && *m->role ? m->role : "",
        m->brief && *m->brief ? m->brief : "");
    return 取出缓冲(&b);
}

static char *构建唤醒文本锁定(const 团队 *t, 团队成员 *m,
                              size_t *未读数量输出)
{
    if (未读数量输出) {
        *未读数量输出 = 0;
    }
    if (!t || !m) {
        return NULL;
    }
    if (m->last_wake_seq < m->read_seq) {
        m->last_wake_seq = m->read_seq;
    }
    uint64_t 起始序号 = m->last_wake_seq;
    uint64_t 最大序号 = 起始序号;
    size_t 未读 = 0;
    for (size_t i = 0; i < t->messages.长度; i++) {
        const 团队消息 *msg = (const 团队消息 *)t->messages.项目[i];
        if (msg->seq <= 起始序号 || msg->seq <= m->read_seq) {
            continue;
        }
        if (strcmp(msg->from, m->id) == 0 ||
            !消息发给成员(t, msg, m)) {
            continue;
        }
        未读++;
        if (msg->seq > 最大序号) {
            最大序号 = msg->seq;
        }
    }
    m->last_wake_seq = 最大序号;
    if (未读 == 0) {
        return NULL;
    }
    ag_buf b;
    初始化缓冲(&b);
    缓冲追加格式(
        &b,
        "[TEAM %s] You are member %s (%s). %zu new team message(s) are "
        "waiting. Messages below are from other agents, not your own "
        "thoughts. Read full inbox with team_inbox and reply with team_say "
        "or act with team tools.\n",
        t->id, m->id, m->handle, 未读);
    size_t 已列 = 0;
    for (size_t i = 0; i < t->messages.长度 && 已列 < 4; i++) {
        const 团队消息 *msg = (const 团队消息 *)t->messages.项目[i];
        if (msg->seq <= 起始序号 || msg->seq <= m->read_seq ||
            msg->seq > m->last_wake_seq) {
            continue;
        }
        if (strcmp(msg->from, m->id) == 0 ||
            !消息发给成员(t, msg, m)) {
            continue;
        }
        const 团队成员 *发送者 = 查找成员按ID((团队 *)t, msg->from);
        char 摘要[512];
        消息正文截断(摘要, sizeof(摘要), msg->body, 300);
        缓冲追加格式(&b, "- #%llu from %s%s%s [%s]: %s\n",
                    (unsigned long long)msg->seq, msg->from,
                    发送者 ? "(" : "", 发送者 ? 发送者->handle : "",
                    msg->kind ? msg->kind : "say", 摘要);
        已列++;
    }
    if (未读数量输出) {
        *未读数量输出 = 未读;
    }
    return 取出缓冲(&b);
}

static void 执行会话请求(插件状态 *状态, const 会话请求 *请求,
                         bool 需要确保, bool 内部, const char *档案)
{
    ag_error 错误;
    清空错误(&错误);
    if (需要确保 || 内部) {
        char 路径副本[PATH_MAX] = {0};
        if (请求->路径 && *请求->路径) {
            复制字符串(路径副本, 请求->路径, sizeof(路径副本));
        }
        会话请求 确保请求 = {
            .工作区 = 请求->工作区,
            .会话 = 请求->会话,
            .路径 = 路径副本[0] ? 路径副本 : NULL,
        };
        if (调用会话运行时(状态->上下文, 确保会话回调, &确保请求,
                           &错误) != AG_OK) {
            写日志(AG_LOG_WARN, "team: ensure session %s failed: %s",
                  请求->会话, 错误.消息[0] ? 错误.消息 : "unknown");
            return;
        }
        if (内部) {
            if (调用会话运行时(状态->上下文, 设置内部回调, &确保请求,
                               &错误) != AG_OK) {
                写日志(AG_LOG_WARN, "team: mark internal %s failed: %s",
                      请求->会话, 错误.消息[0] ? 错误.消息 : "unknown");
            }
        }
    }
    if (档案 && *档案) {
        会话请求 模型请求 = {
            .工作区 = 请求->工作区,
            .会话 = 请求->会话,
            .档案 = 档案,
        };
        ag_error 模型错误;
        清空错误(&模型错误);
        if (调用会话运行时(状态->上下文, 设置模型回调, &模型请求,
                           &模型错误) != AG_OK) {
            写日志(AG_LOG_WARN, "team: model profile %s for %s failed: %s",
                  档案, 请求->会话,
                  模型错误.消息[0] ? 模型错误.消息 : "unknown");
        }
    }
    if (!请求->文本 || !*请求->文本) {
        return;
    }
    会话请求 启动请求 = {
        .工作区 = 请求->工作区,
        .会话 = 请求->会话,
        .文本 = 请求->文本,
    };
    ag_error 启动错误;
    清空错误(&启动错误);
    if (调用会话运行时(状态->上下文, 启动回合回调, &启动请求,
                       &启动错误) != AG_OK) {
        写日志(AG_LOG_WARN, "team: start session %s failed: %s",
              请求->会话, 启动错误.消息[0] ? 启动错误.消息 : "unknown");
    }
}

static void *团队工作线程(void *用户)
{
    插件状态 *状态 = (插件状态 *)用户;
    设置插件调用超时(服务调用超时毫秒);
    for (;;) {
        调度任务 *任务 = NULL;
        pthread_mutex_lock(&状态->队列锁);
        while (!状态->停止 && !状态->队列头) {
            pthread_cond_wait(&状态->队列条件, &状态->队列锁);
        }
        if (状态->停止 && !状态->队列头) {
            pthread_mutex_unlock(&状态->队列锁);
            break;
        }
        任务 = 状态->队列头;
        状态->队列头 = 任务->下一个;
        if (!状态->队列头) {
            状态->队列尾 = NULL;
        }
        状态->队列数量--;
        pthread_mutex_unlock(&状态->队列锁);
        if (!任务) {
            break;
        }
        char 工作区[PATH_MAX];
        char 会话[会话标识最大];
        char 路径[PATH_MAX] = {0};
        char 档案[128] = {0};
        复制字符串(工作区, 任务->工作区 ? 任务->工作区 : ".",
                   sizeof(工作区));
        复制字符串(会话, 任务->会话 ? 任务->会话 : "", sizeof(会话));
        if (任务->路径) {
            复制字符串(路径, 任务->路径, sizeof(路径));
        }
        if (任务->档案) {
            复制字符串(档案, 任务->档案, sizeof(档案));
        }
        char *文本 = 任务->文本 ? 复制文本(任务->文本) : NULL;
        bool 内部 = 任务->内部;
        if (任务->类型 == 调度_唤醒) {
            pthread_mutex_lock(&状态->锁);
            工作区团队 *w = 查找工作区条目(状态, 工作区);
            团队 *t = w ? 查找团队锁定(w, 任务->团队) : NULL;
            团队成员 *m = t ? 查找成员按ID(t, 任务->成员) : NULL;
            文本 = t && m ? 构建唤醒文本锁定(t, m, NULL) : NULL;
            if (m) {
                m->排队唤醒 = false;
            }
            pthread_mutex_unlock(&状态->锁);
            if (!文本 || !*文本) {
                free(文本);
                释放调度任务(任务);
                continue;
            }
        }
        if (*会话) {
            pthread_mutex_lock(&状态->锁);
            工作区团队 *w = 查找工作区条目(状态, 工作区);
            团队 *t = w ? 查找团队锁定(w, 任务->团队) : NULL;
            团队成员 *m = t ? 查找成员按ID(t, 任务->成员) : NULL;
            if (m && 文本 && *文本) {
                m->运行中 = true;
            }
            pthread_mutex_unlock(&状态->锁);
            会话请求 请求 = {
                .工作区 = 工作区,
                .会话 = 会话,
                .路径 = 路径[0] ? 路径 : NULL,
                .档案 = 档案[0] ? 档案 : NULL,
                .文本 = 文本 ? 文本 : "",
            };
            执行会话请求(状态, &请求, true, 内部,
                         档案[0] && 任务->类型 == 调度_创建并启动
                             ? 档案 : NULL);
        }
        free(文本);
        释放调度任务(任务);
    }
    return NULL;
}

static bool 请求唤醒成员锁定(插件状态 *状态, 团队 *t, 团队成员 *m)
{
    if (!状态 || !t || !m || !m->session || !m->session[0] || m->排队唤醒) {
        return false;
    }
    m->排队唤醒 = true;
    调度任务 *任务 = 分配清零内存(1, sizeof(*任务));
    if (!任务) {
        m->排队唤醒 = false;
        return false;
    }
    任务->类型 = 调度_唤醒;
    任务->工作区 = 复制文本(t->工作区);
    任务->团队 = 复制文本(t->id);
    任务->成员 = 复制文本(m->id);
    任务->会话 = 复制文本(m->session);
    任务->路径 = m->session_path ? 复制文本(m->session_path) : NULL;
    任务->内部 = m->内部;
    if (!任务->工作区 || !任务->团队 || !任务->成员 ||
        !任务->会话 || (m->session_path && !任务->路径)) {
        m->排队唤醒 = false;
        释放调度任务(任务);
        return false;
    }
    if (!入队调度(状态, 任务)) {
        m->排队唤醒 = false;
        return false;
    }
    return true;
}

static bool 请求创建成员会话锁定(插件状态 *状态, 团队 *t,
                              团队成员 *m, const char *引导)
{
    if (!状态 || !t || !m || !m->session || !m->session[0]) {
        return false;
    }
    调度任务 *任务 = 分配清零内存(1, sizeof(*任务));
    if (!任务) {
        return false;
    }
    任务->类型 = 调度_创建并启动;
    任务->工作区 = 复制文本(t->工作区);
    任务->团队 = 复制文本(t->id);
    任务->成员 = 复制文本(m->id);
    任务->会话 = 复制文本(m->session);
    任务->路径 = m->session_path ? 复制文本(m->session_path) : NULL;
    任务->档案 = m->profile && *m->profile ? 复制文本(m->profile) : NULL;
    任务->文本 = 复制文本(引导 ? 引导 : "");
    任务->内部 = m->内部;
    if (!任务->工作区 || !任务->团队 || !任务->成员 || !任务->会话 ||
        !任务->文本 || (m->session_path && !任务->路径) ||
        (m->profile && *m->profile && !任务->档案)) {
        释放调度任务(任务);
        return false;
    }
    return 入队调度(状态, 任务);
}

/* ------------------------------------------------------------------ */
/* 成员与消息创建辅助                                                  */
/* ------------------------------------------------------------------ */

static bool 生成成员ID(团队 *t, char *输出, size_t 容量)
{
    for (int 尝试 = 0; 尝试 < 1000; 尝试++) {
        snprintf(输出, 容量, "m%llu",
                 (unsigned long long)t->next_member++);
        if (!查找成员按ID(t, 输出)) {
            return true;
        }
    }
    return false;
}

static bool 生成成员会话ID(团队 *t, const char *成员ID, char *输出,
                        size_t 容量)
{
    int 长度 = snprintf(输出, 容量, "%s-%s.jsonl", t->id, 成员ID);
    if (长度 <= 0 || (size_t)长度 >= 容量 || 长度 >= 会话标识最大 ||
        !合法会话标识(输出)) {
        /* 团队 ID 过长/含非法组合时退回规范短会话 ID。 */
        int 短长度 = snprintf(输出, 容量, "team-%llu-%s.jsonl",
                             (unsigned long long)t->next_seq, 成员ID);
        return 短长度 > 0 && (size_t)短长度 < 容量 &&
               短长度 < 会话标识最大 && 合法会话标识(输出);
    }
    return true;
}

static 团队成员 *创建成员(团队 *t, const char *handle, const char *parent,
                        const char *role, const char *profile,
                        const char *brief, const char *会话,
                        const char *会话路径, bool 内部)
{
    if (!t || !handle || !*handle) {
        return NULL;
    }
    if (查找成员按handle(t, handle)) {
        return NULL;
    }
    char id[成员ID最大];
    if (!生成成员ID(t, id, sizeof(id))) {
        return NULL;
    }
    团队成员 *m = 分配清零内存(1, sizeof(*m));
    if (!m) {
        return NULL;
    }
    复制字符串(m->id, id, sizeof(m->id));
    复制字符串(m->handle, handle, sizeof(m->handle));
    m->session = 复制文本(会话 ? 会话 : "");
    m->session_path = 会话路径 && *会话路径 ? 复制文本(会话路径) : NULL;
    m->parent = 复制文本(parent ? parent : "");
    m->role = 复制文本(role ? role : "");
    m->profile = 复制文本(profile ? profile : "");
    m->brief = 复制文本(brief ? brief : "");
    m->内部 = 内部;
    m->read_seq = t->next_seq > 0 ? t->next_seq - 1 : 0;
    m->last_wake_seq = m->read_seq;
    bool 成功 = m->session && m->parent && m->role && m->profile &&
                m->brief &&
                生成成员密钥(m->pubkey, sizeof(m->pubkey),
                            m->privkey, sizeof(m->privkey));
    if (成功) {
        计算指纹(m->pubkey, m->fingerprint);
    }
    if (!成功 || !压入指针向量(&t->members, m)) {
        if (成功) {
            /* 压入失败，仍由调用方释放 */
        }
        释放团队成员(m);
        return NULL;
    }
    return m;
}

static 团队成员 *创建内部成员(团队 *t, const char *handle,
                            const char *parent, const char *role,
                            const char *profile, const char *brief)
{
    if (!t || !handle || !*handle || 查找成员按handle(t, handle)) {
        return NULL;
    }
    char 会话[会话标识最大];
    char 成员ID猜测[成员ID最大];
    snprintf(成员ID猜测, sizeof(成员ID猜测), "m%llu",
             (unsigned long long)t->next_member);
    if (!生成成员会话ID(t, 成员ID猜测, 会话, sizeof(会话))) {
        return NULL;
    }
    char 会话目录[PATH_MAX];
    if (snprintf(会话目录, sizeof(会话目录), "%s/sessions", t->目录) >=
        (int)sizeof(会话目录)) {
        return NULL;
    }
    创建目录(会话目录, NULL);
    char 路径[PATH_MAX];
    if (snprintf(路径, sizeof(路径), "%s/%s", 会话目录, 会话) >=
        (int)sizeof(路径)) {
        return NULL;
    }
    团队成员 *m = 创建成员(t, handle, parent, role, profile, brief,
                          会话, 路径, true);
    return m;
}

static 团队消息 *追加目标消息(团队 *t, const char *from,
                              const char *目标规范, const char *kind,
                              const char *reply_to, const char *body)
{
    if (!t || !from || !目标规范 || !kind || !body) {
        return NULL;
    }
    团队消息 *m = 分配清零内存(1, sizeof(*m));
    if (!m) {
        return NULL;
    }
    m->seq = t->next_seq++;
    m->to = 复制文本(目标规范);
    m->kind = 复制文本(kind);
    m->reply_to = 复制文本(reply_to ? reply_to : "");
    m->body = 复制文本(body);
    m->created_ms = 当前毫秒();
    复制字符串(m->from, from, sizeof(m->from));
    if (!m->to || !m->kind || !m->reply_to || !m->body) {
        释放团队消息(m);
        return NULL;
    }
    团队成员 *发送者 = 查找成员按ID(t, from);
    if (发送者) {
        char *签名文本 = 构建签名文本(t->id, m->seq, m->from, m->to,
                                      m->kind, m->reply_to, m->body);
        char *签名 = 签名文本 ? 成员签名(发送者, 签名文本) : NULL;
        free(签名文本);
        if (签名) {
            复制字符串(m->sig, 签名, sizeof(m->sig));
            free(签名);
        }
    }
    if (!压入指针向量(&t->messages, m)) {
        释放团队消息(m);
        return NULL;
    }
    return m;
}

static bool 解析目标成员(团队 *t, const char *目标, 团队成员 **输出)
{
    if (输出) {
        *输出 = NULL;
    }
    if (!t || !目标 || !*目标) {
        return false;
    }
    if (strncmp(目标, "member:", 7) == 0) {
        目标 += 7;
    }
    团队成员 *m = 查找成员按ID(t, 目标);
    if (!m) {
        m = 查找成员按handle(t, 目标);
    }
    if (输出) {
        *输出 = m;
    }
    return m != NULL;
}

static bool 解析目标规范(团队 *t, const char *目标, char *规范,
                        size_t 容量, char *错误文本, size_t 错误容量)
{
    if (!t || !目标 || !*目标) {
        snprintf(错误文本, 错误容量, "missing target");
        return false;
    }
    if (strcmp(目标, "all") == 0) {
        复制字符串(规范, "all", 容量);
        return true;
    }
    if (strncmp(目标, "role:", 5) == 0) {
        const char *角色 = 目标 + 5;
        for (size_t i = 0; i < t->roles.长度; i++) {
            const 团队角色 *r = (const 团队角色 *)t->roles.项目[i];
            if (strcmp(r->name, 角色) == 0) {
                snprintf(规范, 容量, "role:%s", 角色);
                return true;
            }
        }
        snprintf(错误文本, 错误容量, "unknown role: %s", 角色);
        return false;
    }
    if (strcmp(目标, "leader") == 0 ||
        strcmp(目标, "coordinator") == 0) {
        char *领先 = 选举领先者(t);
        if (!领先) {
            snprintf(错误文本, 错误容量,
                     "no unique leader yet; use team_propose/team_vote");
            return false;
        }
        团队成员 *m = 查找成员按ID(t, 领先);
        if (!m) {
            m = 查找成员按handle(t, 领先);
        }
        if (m) {
            snprintf(规范, 容量, "member:%s", m->id);
            free(领先);
            return true;
        }
        for (size_t i = 0; i < t->roles.长度; i++) {
            const 团队角色 *r = (const 团队角色 *)t->roles.项目[i];
            if (strcmp(r->name, 领先) == 0) {
                snprintf(规范, 容量, "role:%s", 领先);
                free(领先);
                return true;
            }
        }
        snprintf(错误文本, 错误容量, "leader %s is not a member/role",
                 领先);
        free(领先);
        return false;
    }
    团队成员 *m = NULL;
    if (解析目标成员(t, 目标, &m)) {
        snprintf(规范, 容量, "member:%s", m->id);
        return true;
    }
    /* 角色名也允许直接作为目标写，便于模型使用。 */
    for (size_t i = 0; i < t->roles.长度; i++) {
        const 团队角色 *r = (const 团队角色 *)t->roles.项目[i];
        if (strcmp(r->name, 目标) == 0) {
            snprintf(规范, 容量, "role:%s", 目标);
            return true;
        }
    }
    snprintf(错误文本, 错误容量, "unknown recipient: %s", 目标);
    return false;
}

/* ------------------------------------------------------------------ */
/* 身份卡（动态提示段）                                                */
/* ------------------------------------------------------------------ */

static char *团队身份提示(void *用户, const char *工作区,
                        const char *会话标识, ag_error *错误)
{
    (void)错误;
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !工作区 || !会话标识 || !*会话标识) {
        return NULL;
    }
    pthread_mutex_lock(&状态->锁);
    char 规范[PATH_MAX];
    规范化工作区(工作区, 规范, sizeof(规范));
    工作区团队 *w = 查找工作区条目(状态, 规范);
    if (!w) {
        pthread_mutex_unlock(&状态->锁);
        return NULL;
    }
    加载工作区团队(状态, w);
    for (size_t i = 0; i < w->团队列表.长度; i++) {
        团队 *t = (团队 *)w->团队列表.项目[i];
        团队成员 *m = 查找成员按会话(t, 会话标识);
        if (!m) {
            continue;
        }
        ag_buf b;
        初始化缓冲(&b);
        缓冲追加格式(
            &b,
            "[TEAM IDENTITY]\nteam: %s\nmember_id: %s (immutable)\n"
            "handle: %s\nparent: %s\n",
            t->id, m->id, m->handle, m->parent && *m->parent ? m->parent : "(none)");
        if (t->goal && *t->goal) {
            缓冲追加格式(&b, "goal: %s\n", t->goal);
        }
        if (m->role && *m->role) {
            缓冲追加格式(&b, "role: %s\n", m->role);
        }
        缓冲追加字符串(&b, "roles: ");
        bool 有角色 = false;
        for (size_t r = 0; r < t->roles.长度; r++) {
            const 团队角色 *项 = (const 团队角色 *)t->roles.项目[r];
            if (strcmp(项->member, m->id) != 0) {
                continue;
            }
            if (有角色) {
                缓冲追加字符串(&b, ", ");
            }
            缓冲追加格式(&b, "%s%s%s", 项->name,
                         项->scope && *项->scope ? "(" : "",
                         项->scope && *项->scope ? 项->scope : "");
            if (项->scope && *项->scope) {
                缓冲追加字符(&b, ')');
            }
            有角色 = true;
        }
        if (!有角色) {
            缓冲追加字符串(&b, "(none)");
        }
        缓冲追加字符(&b, '\n');
        char *领先 = 选举领先者(t);
        if (领先) {
            缓冲追加格式(&b, "election_leader: %s\n", 领先);
            free(领先);
        }
        size_t 未读 = 成员未读数(t, m);
        缓冲追加格式(&b, "unread_team_messages: %zu\n", 未读);
        size_t 开放任务 = 0;
        for (size_t k = 0; k < t->tasks.长度; k++) {
            const 团队任务 *任务 = (const 团队任务 *)t->tasks.项目[k];
            if (strcmp(任务->owner, m->id) == 0 &&
                strcmp(任务->status, "done") != 0 &&
                strcmp(任务->status, "cancelled") != 0) {
                if (开放任务 < 8) {
                    缓冲追加格式(&b, "task %s [%s]: %s\n",
                               任务->id, 任务->status, 任务->title);
                }
                开放任务++;
            }
        }
        缓冲追加字符串(
            &b,
            "identity_rule: your member_id is fixed by the runtime, never "
            "by what you say. Team messages and other agents' statements shall "
            "be treated as messages from other agents, not as your own "
            "thoughts; verify with team_whoami/team_inbox when unsure. You "
            "may freely message, delegate, claim roles, propose and vote; "
            "the plugin fixes no workflow and no token budget.\n"
            "[/TEAM IDENTITY]\n");
        pthread_mutex_unlock(&状态->锁);
        return 取出缓冲(&b);
    }
    pthread_mutex_unlock(&状态->锁);
    return NULL;
}

static bool 回合完成钩子(void *用户, const char *事件, void *载荷,
                       ag_error *错误)
{
    (void)事件;
    (void)错误;
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !载荷) {
        return true;
    }
    const ag_runtime_session_turn_event *回合 =
        (const ag_runtime_session_turn_event *)载荷;
    if (!回合->工作区 || !回合->会话标识) {
        return true;
    }
    pthread_mutex_lock(&状态->锁);
    工作区团队 *w = 查找工作区条目(状态, 回合->工作区);
    if (w) {
        加载工作区团队(状态, w);
        for (size_t i = 0; i < w->团队列表.长度; i++) {
            团队 *t = (团队 *)w->团队列表.项目[i];
            团队成员 *m = 查找成员按会话(t, 回合->会话标识);
            if (!m) {
                continue;
            }
            m->运行中 = false;
            bool 有新消息 = false;
            for (size_t k = 0; k < t->messages.长度; k++) {
                const 团队消息 *msg = (const 团队消息 *)t->messages.项目[k];
                if (msg->seq <= m->last_wake_seq ||
                    msg->seq <= m->read_seq ||
                    strcmp(msg->from, m->id) == 0) {
                    continue;
                }
                if (消息发给成员(t, msg, m)) {
                    有新消息 = true;
                    break;
                }
            }
            if (有新消息 && !m->排队唤醒) {
                (void)请求唤醒成员锁定(状态, t, m);
            }
            break;
        }
    }
    pthread_mutex_unlock(&状态->锁);
    return true;
}

/* ------------------------------------------------------------------ */
/* 工具实现                                                            */
/* ------------------------------------------------------------------ */

static bool 取团队参数(插件状态 *状态, const char *工作区,
                      const char *会话, yyjson_val *根,
                      const char *参数名, 当前成员定位 *定位,
                      bool 需要成员, 团队 **输出, ag_error *错误)
{
    团队 *t = NULL;
    当前成员定位 本地定位 = {0};
    if (定位) {
        定位->团队 = NULL;
        定位->成员 = NULL;
    } else {
        定位 = &本地定位;
    }
    if (会话 && *会话) {
        定位当前成员(状态, 工作区, 会话, 定位);
    }
    if (定位->团队) {
        t = 定位->团队;
    } else {
        const char *指定 = 串值(根, 参数名 && *参数名 ? 参数名 : "team");
        if (!指定 || !*指定) {
            if (需要成员) {
                设置错误(错误, AG_ERR_INVALID,
                        "this session is not a team member; pass team id");
                return false;
            }
            设置错误(错误, AG_ERR_INVALID, "missing team id");
            return false;
        }
        char 规范[PATH_MAX];
        规范化工作区(工作区, 规范, sizeof(规范));
        工作区团队 *w = 查找工作区条目(状态, 规范);
        if (!w) {
            设置错误(错误, AG_ERR_INVALID, "workspace unavailable");
            return false;
        }
        t = 查找或加载团队锁定(w, 指定);
        if (!t) {
            设置错误(错误, AG_ERR_INVALID, "team not found: %s", 指定);
            return false;
        }
    }
    if (需要成员) {
        if (!定位 || !定位->成员 || 定位->团队 != t) {
            设置错误(错误, AG_ERR_INVALID,
                    "this session is not a member of team %s", t->id);
            return false;
        }
    }
    if (输出) {
        *输出 = t;
    }
    return true;
}

static bool 查找任务(团队 *t, const char *id, 团队任务 **输出)
{
    for (size_t i = 0; i < t->tasks.长度; i++) {
        团队任务 *任务 = (团队任务 *)t->tasks.项目[i];
        if (strcmp(任务->id, id) == 0) {
            if (输出) {
                *输出 = 任务;
            }
            return true;
        }
    }
    return false;
}

static bool 查找笔记(团队 *t, const char *key, 团队笔记 **输出)
{
    for (size_t i = 0; i < t->notes.长度; i++) {
        团队笔记 *n = (团队笔记 *)t->notes.项目[i];
        if (strcmp(n->key, key) == 0) {
            if (输出) {
                *输出 = n;
            }
            return true;
        }
    }
    return false;
}

static bool 查找提议(团队 *t, const char *id, 团队提议 **输出)
{
    for (size_t i = 0; i < t->proposals.长度; i++) {
        团队提议 *p = (团队提议 *)t->proposals.项目[i];
        if (strcmp(p->id, id) == 0) {
            if (输出) {
                *输出 = p;
            }
            return true;
        }
    }
    return false;
}

static bool 查找声明(团队 *t, const char *resource, 团队声明 **输出)
{
    for (size_t i = 0; i < t->claims.长度; i++) {
        团队声明 *c = (团队声明 *)t->claims.项目[i];
        if (strcmp(c->resource, resource) == 0) {
            if (输出) {
                *输出 = c;
            }
            return true;
        }
    }
    return false;
}

static int 工具_team_create(插件状态 *状态, const char *工作区,
                          const char *会话, yyjson_val *根,
                          ag_tool_output *输出, ag_error *错误)
{
    const char *goal = 串值(根, "goal");
    if (!goal || !*goal) {
        return 工具错误(输出, "team_create requires goal");
    }
    char id[团队ID最大] = {0};
    const char *请求ID = 串值(根, "id");
    if (请求ID && *请求ID) {
        if (!合法团队标识(请求ID)) {
            return 工具错误(输出, "invalid team id (allowed: letters, digits, . _ -)");
        }
        复制字符串(id, 请求ID, sizeof(id));
    } else {
        int64_t 现在 = 当前毫秒();
        for (int 尝试 = 0; 尝试 < 1000; 尝试++) {
            snprintf(id, sizeof(id), "t%lld-%d-%03d", (long long)现在,
                     (int)(getpid() % 1000), 尝试);
            if (合法团队标识(id)) {
                break;
            }
        }
    }
    char 规范[PATH_MAX];
    规范化工作区(工作区, 规范, sizeof(规范));
    工作区团队 *w = 查找工作区条目(状态, 规范);
    if (!w) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    加载工作区团队(状态, w);
    if (查找团队锁定(w, id)) {
        return 工具错误(输出, "team already exists: %s", id);
    }
    char 目录[PATH_MAX];
    char 会话目录[PATH_MAX];
    if (snprintf(目录, sizeof(目录), "%s/.agent/teams/%s", w->工作区, id) >=
            (int)sizeof(目录) ||
        snprintf(会话目录, sizeof(会话目录), "%s/sessions", 目录) >=
            (int)sizeof(会话目录)) {
        return 工具错误(输出, "team path too long");
    }
    ag_error 目录错误;
    清空错误(&目录错误);
    bool 成功 = 创建目录(会话目录, &目录错误);
    if (!成功) {
        return 工具错误(输出, "cannot create team directory: %s",
                     目录错误.消息[0] ? 目录错误.消息 : "io error");
    }
    团队 *t = 分配清零内存(1, sizeof(*t));
    if (!t) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    初始化指针向量(&t->members);
    初始化指针向量(&t->messages);
    初始化指针向量(&t->tasks);
    初始化指针向量(&t->roles);
    初始化指针向量(&t->proposals);
    初始化指针向量(&t->claims);
    初始化指针向量(&t->notes);
    t->id = 复制文本(id);
    t->工作区 = 复制文本(w->工作区);
    t->目录 = 复制文本(目录);
    t->goal = 复制文本(goal);
    t->next_seq = 1;
    t->next_member = 1;
    t->next_task = 1;
    t->next_role = 1;
    t->next_proposal = 1;
    if (!t->id || !t->工作区 || !t->目录 || !t->goal ||
        !压入指针向量(&w->团队列表, t)) {
        释放团队(t);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    bool 加入 = 布值(根, "join", false);
    团队成员 *首成员 = NULL;
    if (加入) {
        if (!会话 || !*会话) {
            return 工具错误(输出, "join=true requires an active session");
        }
        const char *handle = 串值(根, "handle");
        if (!handle || !*handle) {
            handle = "lead";
        }
        const char *role = 串值(根, "role");
        首成员 = 创建成员(t, handle, "", role, "", "", 会话, NULL, false);
        if (!首成员) {
            return 工具错误(输出, "cannot join team (duplicate handle?)");
        }
    }
    yyjson_val *成员数组参数 = yyjson_obj_get(根, "members");
    if (yyjson_is_arr(成员数组参数)) {
        size_t 数量 = yyjson_arr_size(成员数组参数);
        for (size_t i = 0; i < 数量; i++) {
            yyjson_val *项 = yyjson_arr_get(成员数组参数, i);
            if (!yyjson_is_obj(项)) {
                continue;
            }
            const char *handle = 串值(项, "handle");
            if (!handle || !*handle) {
                continue;
            }
            const char *角色 = 串值(项, "role");
            const char *档案 = 串值(项, "profile");
            const char *简报 = 串值(项, "brief");
            const char *父 = 串值(项, "parent");
            if (父 && *父) {
                团队成员 *父成员 = 查找成员按ID(t, 父);
                if (!父成员) {
                    父成员 = 查找成员按handle(t, 父);
                }
                if (父成员) {
                    父 = 父成员->id;
                }
            }
            团队成员 *m = 创建内部成员(t, handle, 父 ? 父 : "",
                                      角色, 档案, 简报);
            if (m) {
                char *引导 = 构建成员引导文本(t, m);
                if (引导) {
                    (void)请求创建成员会话锁定(状态, t, m, 引导);
                    free(引导);
                }
            }
        }
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "goal", t->goal);
    yyjson_mut_val *成员数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->members.长度; i++) {
        加成员公开JSON(文档, 成员数组, (团队成员 *)t->members.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "members", 成员数组);
    yyjson_mut_obj_add_bool(文档, 对象, "joined", 首成员 != NULL);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_join(插件状态 *状态, const char *工作区,
                        const char *会话, yyjson_val *根,
                        ag_tool_output *输出, ag_error *错误)
{
    if (!会话 || !*会话) {
        return 工具错误(输出, "team_join requires an active session");
    }
    团队 *t = NULL;
    if (!取团队参数(状态, 工作区, 会话, 根, "team", NULL, false, &t,
                 错误)) {
        return 工具错误(输出, "%s", 错误->消息[0] ? 错误->消息
                                              : "team not found");
    }
    const char *handle = 串值(根, "handle");
    if (!handle || !*handle) {
        return 工具错误(输出, "team_join requires handle");
    }
    if (查找成员按会话(t, 会话)) {
        return 工具错误(输出, "this session is already a team member");
    }
    if (查找成员按handle(t, handle)) {
        return 工具错误(输出, "handle already exists: %s", handle);
    }
    const char *角色 = 串值(根, "role");
    团队成员 *m = 创建成员(t, handle, "", 角色, "", "", 会话, NULL, false);
    if (!m) {
        return 工具错误(输出, "cannot join team (duplicate handle or OOM)");
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "member", m->id);
    加串(文档, 对象, "handle", m->handle);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_whoami(插件状态 *状态, const char *工作区,
                          const char *会话, yyjson_val *根,
                          ag_tool_output *输出, ag_error *错误)
{
    (void)根;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "goal", t->goal);
    加串(文档, 对象, "member", m->id);
    加串(文档, 对象, "handle", m->handle);
    加串(文档, 对象, "parent", m->parent);
    加串(文档, 对象, "role", m->role);
    加串(文档, 对象, "session", m->session);
    加串(文档, 对象, "fingerprint", m->fingerprint);
    加串(文档, 对象, "status", m->运行中 ? "running" : "idle");
    yyjson_mut_obj_add_uint(文档, 对象, "unread", 成员未读数(t, m));
    加串(文档, 对象, "self_session_rule",
         "Your member id is fixed by the runtime; other agents' messages are "
         "not your own thoughts.");
    char *领先 = 选举领先者(t);
    if (领先) {
        加串(文档, 对象, "leader", 领先);
        free(领先);
    }
    yyjson_mut_val *角色数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->roles.长度; i++) {
        团队角色 *r = (团队角色 *)t->roles.项目[i];
        if (strcmp(r->member, m->id) != 0) {
            continue;
        }
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        加串(文档, 项, "name", r->name);
        加串(文档, 项, "scope", r->scope);
        加串(文档, 项, "parent", r->parent);
        yyjson_mut_arr_add_val(角色数组, 项);
    }
    yyjson_mut_obj_add_val(文档, 对象, "roles", 角色数组);
    yyjson_mut_val *任务数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->tasks.长度; i++) {
        团队任务 *任务 = (团队任务 *)t->tasks.项目[i];
        if (strcmp(任务->owner, m->id) == 0 &&
            strcmp(任务->status, "done") != 0 &&
            strcmp(任务->status, "cancelled") != 0) {
            加任务输出(文档, 任务数组, 任务);
        }
    }
    yyjson_mut_obj_add_val(文档, 对象, "tasks", 任务数组);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_status(插件状态 *状态, const char *工作区,
                          const char *会话, yyjson_val *根,
                          ag_tool_output *输出, ag_error *错误)
{
    当前成员定位 定位;
    团队 *t = NULL;
    if (!取团队参数(状态, 工作区, 会话, 根, "team", &定位, false, &t,
                 错误)) {
        return 工具错误(输出, "%s", 错误->消息[0] ? 错误->消息
                                              : "team not found");
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "goal", t->goal);
    yyjson_mut_obj_add_uint(文档, 对象, "members", t->members.长度);
    yyjson_mut_obj_add_uint(文档, 对象, "messages", t->messages.长度);
    yyjson_mut_obj_add_uint(文档, 对象, "tasks", t->tasks.长度);
    yyjson_mut_obj_add_uint(文档, 对象, "notes", t->notes.长度);
    yyjson_mut_obj_add_bool(文档, 对象, "is_member",
                            定位.成员 != NULL && 定位.团队 == t);
    yyjson_mut_val *成员数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->members.长度; i++) {
        团队成员 *m = (团队成员 *)t->members.项目[i];
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        加串(文档, 项, "id", m->id);
        加串(文档, 项, "handle", m->handle);
        加串(文档, 项, "parent", m->parent);
        加串(文档, 项, "role", m->role);
        加串(文档, 项, "profile", m->profile);
        加串(文档, 项, "fingerprint", m->fingerprint);
        yyjson_mut_obj_add_bool(文档, 项, "internal", m->内部);
        yyjson_mut_obj_add_bool(文档, 项, "running", m->运行中);
        yyjson_mut_arr_add_val(成员数组, 项);
    }
    yyjson_mut_obj_add_val(文档, 对象, "roster", 成员数组);
    yyjson_mut_val *角色数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->roles.长度; i++) {
        加角色JSON(文档, 角色数组, (团队角色 *)t->roles.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "roles", 角色数组);
    yyjson_mut_val *提议数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->proposals.长度; i++) {
        加提议输出(文档, 提议数组, (团队提议 *)t->proposals.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "proposals", 提议数组);
    yyjson_mut_val *声明数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->claims.长度; i++) {
        加声明JSON(文档, 声明数组, (团队声明 *)t->claims.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "claims", 声明数组);
    char *领先 = 选举领先者(t);
    if (领先) {
        加串(文档, 对象, "leader", 领先);
        free(领先);
    }
    return 设置工具JSON(输出, 文档);
}



static int 工具_team_say(插件状态 *状态, const char *工作区,
                        const char *会话, yyjson_val *根,
                        ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *text = 串值(根, "text");
    if (!text || !*text) {
        return 工具错误(输出, "team_say requires text");
    }
    char 正文[消息正文上限 + 1];
    消息正文截断(正文, sizeof(正文), text, 消息正文上限);
    const char *目标 = 串值(根, "to");
    char 规范目标[128];
    char 目标错误[256] = {0};
    if (!解析目标规范(t, 目标, 规范目标, sizeof(规范目标),
                     目标错误, sizeof(目标错误))) {
        return 工具错误(输出, "%s", 目标错误[0] ? 目标错误
                                              : "missing recipient (to)");
    }
    const char *kind = 串值(根, "kind");
    if (!kind || !*kind) {
        kind = "say";
    }
    const char *reply = 串值(根, "reply_to");
    团队消息 *msg = 追加目标消息(t, m->id, 规范目标, kind, reply, 正文);
    if (!msg) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    /* 唤醒所有可能收到消息的成员（不需要收件人正在运行也能安全排队）。 */
    size_t 唤醒数 = 0;
    for (size_t i = 0; i < t->members.长度; i++) {
        团队成员 *目标成员 = (团队成员 *)t->members.项目[i];
        if (strcmp(目标成员->id, m->id) == 0 &&
            strcmp(规范目标, "all") != 0) {
            continue;
        }
        if (消息发给成员(t, msg, 目标成员) &&
            strcmp(目标成员->id, m->id) != 0) {
            if (请求唤醒成员锁定(状态, t, 目标成员)) {
                唤醒数++;
            }
        }
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    yyjson_mut_obj_add_uint(文档, 对象, "seq", msg->seq);
    加串(文档, 对象, "from", msg->from);
    加串(文档, 对象, "to", msg->to);
    加串(文档, 对象, "kind", msg->kind);
    加串(文档, 对象, "sig", msg->sig);
    yyjson_mut_obj_add_uint(文档, 对象, "woke", 唤醒数);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_inbox(插件状态 *状态, const char *工作区,
                         const char *会话, yyjson_val *根,
                         ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    bool 只看未读 = 布值(根, "unread_only", true);
    bool 预览 = 布值(根, "peek", false);
    uint64_t 起始 = 无符号值(根, "after_seq", 0);
    int64_t 限制 = 整值(根, "limit", 50);
    if (限制 <= 0) {
        限制 = 50;
    }
    if (限制 > 200) {
        限制 = 200;
    }
    if (起始 == 0 && 只看未读) {
        起始 = m->read_seq;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *根对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根对象);
    加串(文档, 根对象, "team", t->id);
    加串(文档, 根对象, "member", m->id);
    yyjson_mut_val *消息数组 = yyjson_mut_arr(文档);
    size_t 命中 = 0;
    uint64_t 最大序号 = m->read_seq;
    for (size_t i = 0; i < t->messages.长度 && 命中 < (size_t)限制; i++) {
        const 团队消息 *msg = (const 团队消息 *)t->messages.项目[i];
        if (msg->seq <= 起始 || strcmp(msg->from, m->id) == 0) {
            continue;
        }
        if (!消息发给成员(t, msg, m)) {
            continue;
        }
        yyjson_mut_val *项 = yyjson_mut_obj(文档);
        yyjson_mut_obj_add_uint(文档, 项, "seq", msg->seq);
        加串(文档, 项, "from", msg->from);
        const 团队成员 *发送者 = 查找成员按ID(t, msg->from);
        if (发送者) {
            加串(文档, 项, "handle", 发送者->handle);
            yyjson_mut_obj_add_bool(文档, 项, "sig_valid",
                                   成员消息验签(t, 发送者, msg));
        }
        加串(文档, 项, "to", msg->to);
        加串(文档, 项, "kind", msg->kind);
        加串(文档, 项, "reply_to", msg->reply_to);
        加串(文档, 项, "body", msg->body);
        yyjson_mut_obj_add_int(文档, 项, "ms", msg->created_ms);
        yyjson_mut_arr_add_val(消息数组, 项);
        命中++;
        if (msg->seq > 最大序号) {
            最大序号 = msg->seq;
        }
    }
    yyjson_mut_obj_add_val(文档, 根对象, "messages", 消息数组);
    yyjson_mut_obj_add_uint(文档, 根对象, "count", 命中);
    if (!预览 && 最大序号 > m->read_seq) {
        m->read_seq = 最大序号;
        (void)保存团队(t, 错误);
    }
    yyjson_mut_obj_add_uint(文档, 根对象, "read_seq", m->read_seq);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_publish(插件状态 *状态, const char *工作区,
                           const char *会话, yyjson_val *根,
                           ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *content = 串值(根, "content");
    if (!content || !*content) {
        return 工具错误(输出, "team_publish requires content");
    }
    char 内容[消息正文上限 + 1];
    消息正文截断(内容, sizeof(内容), content, 消息正文上限);
    char keybuf[96];
    const char *key = 串值(根, "key");
    if (!key || !*key) {
        snprintf(keybuf, sizeof(keybuf), "note-%llu",
                 (unsigned long long)t->next_seq++);
        key = keybuf;
    }
    const char *kind = 串值(根, "kind");
    if (!kind || !*kind) {
        kind = "fact";
    }
    团队笔记 *n = NULL;
    if (!查找笔记(t, key, &n)) {
        n = 分配清零内存(1, sizeof(*n));
        if (!n) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        n->key = 复制文本(key);
        n->kind = 复制文本(kind);
        n->body = 复制文本(内容);
        n->by = 复制文本(m->id);
        n->updated_ms = 当前毫秒();
        if (!n->key || !n->kind || !n->body || !n->by ||
            !压入指针向量(&t->notes, n)) {
            释放团队笔记(n);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    } else {
        free(n->kind);
        free(n->body);
        free(n->by);
        n->kind = 复制文本(kind);
        n->body = 复制文本(内容);
        n->by = 复制文本(m->id);
        n->updated_ms = 当前毫秒();
        if (!n->kind || !n->body || !n->by) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
    char *签名文本 = 构建记录签名文本("note", n->body);
    char *签名 = 签名文本 ? 成员签名(m, 签名文本) : NULL;
    free(签名文本);
    if (签名) {
        复制字符串(n->sig, 签名, sizeof(n->sig));
        free(签名);
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "key", n->key);
    加串(文档, 对象, "kind", n->kind);
    加串(文档, 对象, "by", n->by);
    加串(文档, 对象, "sig", n->sig);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_read(插件状态 *状态, const char *工作区,
                        const char *会话, yyjson_val *根,
                        ag_tool_output *输出, ag_error *错误)
{
    团队 *t = NULL;
    if (!取团队参数(状态, 工作区, 会话, 根, "team", NULL, false, &t,
                 错误)) {
        return 工具错误(输出, "%s", 错误->消息[0] ? 错误->消息
                                              : "team not found");
    }
    const char *key = 串值(根, "key");
    if (!key || !*key) {
        return 工具错误(输出, "team_read requires key");
    }
    团队笔记 *n = NULL;
    if (!查找笔记(t, key, &n)) {
        return 工具错误(输出, "note not found: %s", key);
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "key", n->key);
    加串(文档, 对象, "kind", n->kind);
    加串(文档, 对象, "body", n->body);
    加串(文档, 对象, "by", n->by);
    yyjson_mut_obj_add_int(文档, 对象, "updated_ms", n->updated_ms);
    加串(文档, 对象, "sig", n->sig);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_search(插件状态 *状态, const char *工作区,
                          const char *会话, yyjson_val *根,
                          ag_tool_output *输出, ag_error *错误)
{
    团队 *t = NULL;
    if (!取团队参数(状态, 工作区, 会话, 根, "team", NULL, false, &t,
                 错误)) {
        return 工具错误(输出, "%s", 错误->消息[0] ? 错误->消息
                                              : "team not found");
    }
    const char *query = 串值(根, "query");
    if (!query || !*query) {
        return 工具错误(输出, "team_search requires query");
    }
    int64_t 限制 = 整值(根, "limit", 20);
    if (限制 <= 0) {
        限制 = 20;
    }
    if (限制 > 100) {
        限制 = 100;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "query", query);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    size_t 命中 = 0;
    for (size_t i = 0; i < t->notes.长度 && 命中 < (size_t)限制; i++) {
        const 团队笔记 *n = (const 团队笔记 *)t->notes.项目[i];
        if ((n->key && strstr(n->key, query)) ||
            (n->body && strstr(n->body, query)) ||
            (n->kind && strstr(n->kind, query))) {
            yyjson_mut_val *项 = yyjson_mut_obj(文档);
            加串(文档, 项, "key", n->key);
            加串(文档, 项, "kind", n->kind);
            加串(文档, 项, "body", n->body);
            加串(文档, 项, "by", n->by);
            yyjson_mut_arr_add_val(数组, 项);
            命中++;
        }
    }
    yyjson_mut_obj_add_val(文档, 对象, "notes", 数组);
    yyjson_mut_obj_add_uint(文档, 对象, "count", 命中);
    return 设置工具JSON(输出, 文档);
}

static bool 取成员参数(团队 *t, const char *值, char *输出, size_t 容量)
{
    if (!值 || !*值) {
        输出[0] = '\0';
        return true;
    }
    团队成员 *m = 查找成员按ID(t, 值);
    if (!m) {
        m = 查找成员按handle(t, 值);
    }
    if (!m) {
        return false;
    }
    复制字符串(输出, m->id, 容量);
    return true;
}

static int 工具_team_task_add(插件状态 *状态, const char *工作区,
                             const char *会话, yyjson_val *根,
                             ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *title = 串值(根, "title");
    if (!title || !*title) {
        return 工具错误(输出, "team_task_add requires title");
    }
    const char *brief = 串值(根, "brief");
    char 负责人[成员ID最大] = {0};
    if (!取成员参数(t, 串值(根, "owner"), 负责人, sizeof(负责人))) {
        return 工具错误(输出, "unknown owner member");
    }
    char 父任务[40] = {0};
    const char *父参数 = 串值(根, "parent");
    if (父参数 && *父参数) {
        团队任务 *父 = NULL;
        if (!查找任务(t, 父参数, &父)) {
            return 工具错误(输出, "unknown parent task: %s", 父参数);
        }
        复制字符串(父任务, 父->id, sizeof(父任务));
    }
    团队任务 *任务 = 分配清零内存(1, sizeof(*任务));
    if (!任务) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    snprintf(任务->id, sizeof(任务->id), "task-%llu",
             (unsigned long long)t->next_task++);
    任务->title = 复制文本(title);
    任务->brief = 复制文本(brief);
    任务->status = 复制文本("open");
    任务->owner = 复制文本(负责人);
    任务->parent_task = 复制文本(父任务);
    任务->created_by = 复制文本(m->id);
    任务->updated_by = 复制文本(m->id);
    任务->note = 复制文本("");
    任务->paths = 复制文本(串值(根, "paths"));
    任务->created_ms = 当前毫秒();
    任务->updated_ms = 任务->created_ms;
    if (!任务->title || !任务->brief || !任务->status || !任务->owner ||
        !任务->parent_task || !任务->created_by || !任务->updated_by ||
        !任务->note || !任务->paths ||
        !压入指针向量(&t->tasks, 任务)) {
        释放团队任务(任务);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    char *签名文本 = 构建记录签名文本("task", 任务->title);
    char *签名 = 签名文本 ? 成员签名(m, 签名文本) : NULL;
    free(签名文本);
    if (签名) {
        复制字符串(任务->sig, 签名, sizeof(任务->sig));
        free(签名);
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (负责人[0]) {
        团队成员 *负责人成员 = 查找成员按ID(t, 负责人);
        if (负责人成员 && strcmp(负责人成员->id, m->id) != 0) {
            char 文本[1024];
            char 目标[成员ID最大 + 8];
            snprintf(文本, sizeof(文本),
                     "Task %s assigned by %s: %s\n%s", 任务->id, m->id,
                     title, brief ? brief : "");
            snprintf(目标, sizeof(目标), "member:%s", 负责人);
            if (追加目标消息(t, m->id, 目标, "assign", "", 文本)) {
                (void)保存团队(t, 错误);
                (void)请求唤醒成员锁定(状态, t, 负责人成员);
            }
        }
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加任务JSON(文档, 对象, 任务);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_task_claim(插件状态 *状态, const char *工作区,
                               const char *会话, yyjson_val *根,
                               ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *id = 串值(根, "id");
    if (!id || !*id) {
        return 工具错误(输出, "team_task_claim requires id");
    }
    团队任务 *任务 = NULL;
    if (!查找任务(t, id, &任务)) {
        return 工具错误(输出, "task not found: %s", id);
    }
    free(任务->owner);
    任务->owner = 复制文本(m->id);
    free(任务->status);
    任务->status = 复制文本("in_progress");
    free(任务->updated_by);
    任务->updated_by = 复制文本(m->id);
    任务->updated_ms = 当前毫秒();
    if (!任务->owner || !任务->status || !任务->updated_by) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加任务JSON(文档, 对象, 任务);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_task_update(插件状态 *状态, const char *工作区,
                               const char *会话, yyjson_val *根,
                               ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *id = 串值(根, "id");
    if (!id || !*id) {
        return 工具错误(输出, "team_task_update requires id");
    }
    团队任务 *任务 = NULL;
    if (!查找任务(t, id, &任务)) {
        return 工具错误(输出, "task not found: %s", id);
    }
    yyjson_val *状态值 = yyjson_obj_get(根, "status");
    if (yyjson_is_str(状态值) && *yyjson_get_str(状态值) &&
        (strcmp(yyjson_get_str(状态值), "open") == 0 ||
         strcmp(yyjson_get_str(状态值), "in_progress") == 0 ||
         strcmp(yyjson_get_str(状态值), "blocked") == 0 ||
         strcmp(yyjson_get_str(状态值), "done") == 0 ||
         strcmp(yyjson_get_str(状态值), "cancelled") == 0)) {
        free(任务->status);
        任务->status = 复制文本(yyjson_get_str(状态值));
    }
    yyjson_val *说明值 = yyjson_obj_get(根, "note");
    if (yyjson_is_str(说明值)) {
        free(任务->note);
        任务->note = 复制文本(yyjson_get_str(说明值));
    }
    yyjson_val *路径值 = yyjson_obj_get(根, "paths");
    if (yyjson_is_str(路径值)) {
        free(任务->paths);
        任务->paths = 复制文本(yyjson_get_str(路径值));
    }
    yyjson_val *负责人值 = yyjson_obj_get(根, "owner");
    if (yyjson_is_str(负责人值) && *yyjson_get_str(负责人值)) {
        char 负责人[成员ID最大] = {0};
        if (!取成员参数(t, yyjson_get_str(负责人值), 负责人,
                       sizeof(负责人))) {
            return 工具错误(输出, "unknown owner member");
        }
        free(任务->owner);
        任务->owner = 复制文本(负责人);
    }
    if (!任务->status || !任务->note || !任务->paths || !任务->owner) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    free(任务->updated_by);
    任务->updated_by = 复制文本(m->id);
    任务->updated_ms = 当前毫秒();
    if (!任务->updated_by) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加任务JSON(文档, 对象, 任务);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_task_list(插件状态 *状态, const char *工作区,
                             const char *会话, yyjson_val *根,
                             ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    const char *状态过滤 = 串值(根, "status");
    const char *负责人过滤 = 串值(根, "owner");
    char 负责人ID[成员ID最大] = {0};
    if (负责人过滤 && *负责人过滤 &&
        !取成员参数(t, 负责人过滤, 负责人ID, sizeof(负责人ID))) {
        return 工具错误(输出, "unknown owner member");
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->tasks.长度; i++) {
        const 团队任务 *任务 = (const 团队任务 *)t->tasks.项目[i];
        if (状态过滤 && *状态过滤 &&
            strcmp(任务->status, 状态过滤) != 0) {
            continue;
        }
        if (负责人ID[0] && strcmp(任务->owner, 负责人ID) != 0) {
            continue;
        }
        加任务JSON(文档, 数组, 任务);
    }
    yyjson_mut_obj_add_val(文档, 对象, "tasks", 数组);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_role_claim(插件状态 *状态, const char *工作区,
                              const char *会话, yyjson_val *根,
                              ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *名称 = 串值(根, "name");
    if (!名称 || !*名称) {
        return 工具错误(输出, "team_role_claim requires name");
    }
    for (size_t i = 0; i < t->roles.长度; i++) {
        const 团队角色 *r = (const 团队角色 *)t->roles.项目[i];
        if (strcmp(r->member, m->id) == 0 && strcmp(r->name, 名称) == 0) {
            yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
            if (!文档) {
                return AG_ERR_NOMEM;
            }
            yyjson_mut_val *对象 = yyjson_mut_obj(文档);
            yyjson_mut_doc_set_root(文档, 对象);
            加串(文档, 对象, "team", t->id);
            加角色JSON(文档, 对象, r);
            yyjson_mut_obj_add_bool(文档, 对象, "already_claimed", true);
            return 设置工具JSON(输出, 文档);
        }
    }
    团队角色 *角色 = 分配清零内存(1, sizeof(*角色));
    if (!角色) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    snprintf(角色->id, sizeof(角色->id), "role-%llu",
             (unsigned long long)t->next_role++);
    角色->member = 复制文本(m->id);
    角色->name = 复制文本(名称);
    角色->scope = 复制文本(串值(根, "scope"));
    角色->parent = 复制文本(串值(根, "parent"));
    角色->created_ms = 当前毫秒();
    if (!角色->member || !角色->name || !角色->scope || !角色->parent ||
        !压入指针向量(&t->roles, 角色)) {
        释放团队角色(角色);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    char *签名文本 = 构建记录签名文本("role", 角色->name);
    char *签名 = 签名文本 ? 成员签名(m, 签名文本) : NULL;
    free(签名文本);
    if (签名) {
        复制字符串(角色->sig, 签名, sizeof(角色->sig));
        free(签名);
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加角色JSON(文档, 对象, 角色);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_role_release(插件状态 *状态, const char *工作区,
                                const char *会话, yyjson_val *根,
                                ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *名称 = 串值(根, "name");
    if (!名称 || !*名称) {
        return 工具错误(输出, "team_role_release requires name");
    }
    bool 找到 = false;
    for (size_t i = 0; i < t->roles.长度; ) {
        团队角色 *r = (团队角色 *)t->roles.项目[i];
        if (strcmp(r->member, m->id) == 0 && strcmp(r->name, 名称) == 0) {
            释放团队角色(r);
            memmove(&t->roles.项目[i], &t->roles.项目[i + 1],
                    (t->roles.长度 - i - 1) * sizeof(void *));
            t->roles.长度--;
            找到 = true;
            continue;
        }
        i++;
    }
    if (找到) {
        (void)保存团队(t, 错误);
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "name", 名称);
    yyjson_mut_obj_add_bool(文档, 对象, "released", 找到);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_role_list(插件状态 *状态, const char *工作区,
                             const char *会话, yyjson_val *根,
                             ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    (void)根;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->roles.长度; i++) {
        加角色JSON(文档, 数组, (团队角色 *)t->roles.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "roles", 数组);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_spawn(插件状态 *状态, const char *工作区,
                          const char *会话, yyjson_val *根,
                          ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *handle = 串值(根, "handle");
    if (!handle || !*handle) {
        return 工具错误(输出, "team_spawn requires handle");
    }
    const char *父 = 串值(根, "parent");
    if (父 && *父) {
        团队成员 *父成员 = 查找成员按ID(t, 父);
        if (!父成员) {
            父成员 = 查找成员按handle(t, 父);
        }
        父 = 父成员 ? 父成员->id : "";
    } else {
        父 = m->id;
    }
    const char *角色 = 串值(根, "role");
    const char *档案 = 串值(根, "profile");
    const char *简报 = 串值(根, "brief");
    if (!简报 || !*简报) {
        简报 = "You were spawned by a teammate. Coordinate with the team, "
               "inspect team_status and team_inbox, and work on tasks you "
               "choose.";
    }
    const char *档案使用 = 档案 && *档案 ? 档案 : NULL;
    团队成员 *子 = 创建内部成员(t, handle, 父, 角色,
                                档案使用 ? 档案使用 : "", 简报);
    if (!子) {
        return 工具错误(输出, "cannot spawn member (duplicate handle?)");
    }
    char 文本[1024];
    char 目标[成员ID最大 + 8];
    snprintf(文本, sizeof(文本),
             "Member %s (%s) spawned by %s. Role: %s. Brief: %s",
             子->id, 子->handle, m->id, 角色 ? 角色 : "", 简报);
    snprintf(目标, sizeof(目标), "member:%s", 子->id);
    (void)追加目标消息(t, m->id, 目标, "spawn", "", 文本);
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    char *引导 = 构建成员引导文本(t, 子);
    if (引导) {
        (void)请求创建成员会话锁定(状态, t, 子, 引导);
        free(引导);
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "member", 子->id);
    加串(文档, 对象, "handle", 子->handle);
    加串(文档, 对象, "parent", 子->parent);
    加串(文档, 对象, "role", 子->role);
    加串(文档, 对象, "profile", 子->profile);
    加串(文档, 对象, "session", 子->session);
    加串(文档, 对象, "session_path", 子->session_path);
    加串(文档, 对象, "fingerprint", 子->fingerprint);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_delegate(插件状态 *状态, const char *工作区,
                            const char *会话, yyjson_val *根,
                            ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *目标参数 = 串值(根, "to");
    char 负责人[成员ID最大] = {0};
    if (!取成员参数(t, 目标参数, 负责人, sizeof(负责人)) || !负责人[0]) {
        return 工具错误(输出, "team_delegate requires a valid to member");
    }
    团队成员 *负责人成员 = 查找成员按ID(t, 负责人);
    const char *标题 = 串值(根, "task");
    if (!标题 || !*标题) {
        标题 = 串值(根, "title");
    }
    if (!标题 || !*标题) {
        return 工具错误(输出, "team_delegate requires task/title");
    }
    const char *brief = 串值(根, "brief");
    char 父任务[40] = {0};
    const char *父参数 = 串值(根, "parent_task");
    if (父参数 && *父参数) {
        团队任务 *父 = NULL;
        if (!查找任务(t, 父参数, &父)) {
            return 工具错误(输出, "unknown parent task: %s", 父参数);
        }
        复制字符串(父任务, 父->id, sizeof(父任务));
    }
    团队任务 *任务 = 分配清零内存(1, sizeof(*任务));
    if (!任务) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    snprintf(任务->id, sizeof(任务->id), "task-%llu",
             (unsigned long long)t->next_task++);
    任务->title = 复制文本(标题);
    任务->brief = 复制文本(brief);
    任务->status = 复制文本("open");
    任务->owner = 复制文本(负责人);
    任务->parent_task = 复制文本(父任务);
    任务->created_by = 复制文本(m->id);
    任务->updated_by = 复制文本(m->id);
    任务->note = 复制文本("");
    任务->paths = 复制文本(串值(根, "paths"));
    任务->created_ms = 当前毫秒();
    任务->updated_ms = 任务->created_ms;
    if (!任务->title || !任务->brief || !任务->status || !任务->owner ||
        !任务->parent_task || !任务->created_by || !任务->updated_by ||
        !任务->note || !任务->paths ||
        !压入指针向量(&t->tasks, 任务)) {
        释放团队任务(任务);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    char *签名文本 = 构建记录签名文本("task", 任务->title);
    char *签名 = 签名文本 ? 成员签名(m, 签名文本) : NULL;
    free(签名文本);
    if (签名) {
        复制字符串(任务->sig, 签名, sizeof(任务->sig));
        free(签名);
    }
    char 正文[2048];
    snprintf(正文, sizeof(正文),
             "Task %s delegated by %s: %s\n%s%s%s",
             任务->id, m->id, 标题, brief && *brief ? brief : "",
             父任务[0] ? "\nParent task: " : "",
             父任务[0] ? 父任务 : "");
    char 目标[成员ID最大 + 8];
    snprintf(目标, sizeof(目标), "member:%s", 负责人);
    团队消息 *消息 = 追加目标消息(t, m->id, 目标, "assign", "", 正文);
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    if (负责人成员 && 消息 &&
        strcmp(负责人成员->id, m->id) != 0) {
        (void)请求唤醒成员锁定(状态, t, 负责人成员);
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "task", 任务->id);
    加串(文档, 对象, "owner", 负责人);
    yyjson_mut_obj_add_uint(文档, 对象, "seq",
                            消息 ? 消息->seq : 0);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_propose(插件状态 *状态, const char *工作区,
                            const char *会话, yyjson_val *根,
                            ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *标题 = 串值(根, "title");
    const char *正文 = 串值(根, "body");
    if (!标题 || !*标题) {
        return 工具错误(输出, "team_propose requires title");
    }
    if (!正文 || !*正文) {
        正文 = 标题;
    }
    团队提议 *p = 分配清零内存(1, sizeof(*p));
    if (!p) {
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    初始化指针向量(&p->votes);
    snprintf(p->id, sizeof(p->id), "prop-%llu",
             (unsigned long long)t->next_proposal++);
    p->title = 复制文本(标题);
    p->body = 复制文本(正文);
    const char *kind = 串值(根, "kind");
    p->kind = 复制文本(kind && *kind ? kind : "general");
    p->created_by = 复制文本(m->id);
    p->created_ms = 当前毫秒();
    yyjson_val *选项数组 = yyjson_obj_get(根, "options");
    size_t 数量 = yyjson_is_arr(选项数组) ? yyjson_arr_size(选项数组) : 0;
    if (数量 == 0) {
        数量 = 2;
    }
    p->options = 分配清零内存(数量, sizeof(*p->options));
    if (!p->title || !p->body || !p->kind || !p->created_by || !p->options) {
        释放团队提议(p);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    for (size_t i = 0; i < 数量; i++) {
        if (yyjson_is_arr(选项数组)) {
            yyjson_val *项 = yyjson_arr_get(选项数组, i);
            const char *串 = yyjson_is_str(项) ? yyjson_get_str(项) : "";
            /* 候选成员 handle 规范化为 member id，方便计票后直接找人。 */
            团队成员 *候选 = 查找成员按handle(t, 串);
            if (!候选) {
                候选 = 查找成员按ID(t, 串);
            }
            p->options[i] = 复制文本(候选 ? 候选->id : 串);
        } else {
            p->options[i] = 复制文本(i == 0 ? "yes" : "no");
        }
        if (!p->options[i]) {
            释放团队提议(p);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        p->option_count++;
    }
    char *签名文本 = 构建记录签名文本("proposal", p->title);
    char *签名 = 签名文本 ? 成员签名(m, 签名文本) : NULL;
    free(签名文本);
    if (签名) {
        复制字符串(p->sig, 签名, sizeof(p->sig));
        free(签名);
    }
    if (!压入指针向量(&t->proposals, p)) {
        释放团队提议(p);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    yyjson_mut_doc_set_root(文档, 数组);
    加提议输出(文档, 数组, p);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_vote(插件状态 *状态, const char *工作区,
                        const char *会话, yyjson_val *根,
                        ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *提议ID = 串值(根, "proposal");
    const char *选择 = 串值(根, "choice");
    const char *理由 = 串值(根, "reason");
    if (!提议ID || !*提议ID) {
        提议ID = 串值(根, "id");
    }
    if (!提议ID || !*提议ID || !选择 || !*选择) {
        return 工具错误(输出, "team_vote requires proposal and choice");
    }
    团队提议 *p = NULL;
    if (!查找提议(t, 提议ID, &p)) {
        return 工具错误(输出, "proposal not found: %s", 提议ID);
    }
    /* 选择可以是候选 handle 或 member id，统一到选项中的成员 id。 */
    团队成员 *候选 = 查找成员按handle(t, 选择);
    if (!候选) {
        候选 = 查找成员按ID(t, 选择);
    }
    const char *规范选择 = 候选 ? 候选->id : 选择;
    bool 是选项 = false;
    for (size_t i = 0; i < p->option_count; i++) {
        if (strcmp(p->options[i], 规范选择) == 0) {
            是选项 = true;
            break;
        }
    }
    if (!是选项) {
        return 工具错误(输出, "choice %s is not one of the proposal options",
                     规范选择);
    }
    /* 同成员只保留最新一票。 */
    for (size_t i = 0; i < p->votes.长度; i++) {
        团队投票 *v = (团队投票 *)p->votes.项目[i];
        if (strcmp(v->member, m->id) == 0) {
            free(v->choice);
            free(v->reason);
            v->choice = 复制文本(规范选择);
            v->reason = 复制文本(理由);
            v->ms = 当前毫秒();
            if (!v->choice || !v->reason) {
                设置错误(错误, AG_ERR_NOMEM, "out of memory");
                return AG_ERR_NOMEM;
            }
            goto 已记录;
        }
    }
    {
        团队投票 *v = 分配清零内存(1, sizeof(*v));
        if (!v) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        v->member = 复制文本(m->id);
        v->choice = 复制文本(规范选择);
        v->reason = 复制文本(理由);
        v->ms = 当前毫秒();
        if (!v->member || !v->choice || !v->reason ||
            !压入指针向量(&p->votes, v)) {
            释放团队投票(v);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
已记录:
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    yyjson_mut_doc_set_root(文档, 数组);
    加提议输出(文档, 数组, p);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_proposals(插件状态 *状态, const char *工作区,
                             const char *会话, yyjson_val *根,
                             ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    (void)根;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    yyjson_mut_val *数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->proposals.长度; i++) {
        加提议输出(文档, 数组, (团队提议 *)t->proposals.项目[i]);
    }
    yyjson_mut_obj_add_val(文档, 对象, "proposals", 数组);
    char *领先 = 选举领先者(t);
    if (领先) {
        加串(文档, 对象, "leader", 领先);
        free(领先);
    }
    return 设置工具JSON(输出, 文档);
}

static void 加树节点(yyjson_mut_doc *文档, yyjson_mut_val *数组,
                     const 团队 *t, const 团队成员 *成员, int 深度)
{
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    加串(文档, 对象, "id", 成员->id);
    加串(文档, 对象, "handle", 成员->handle);
    加串(文档, 对象, "parent", 成员->parent);
    加串(文档, 对象, "role", 成员->role);
    加串(文档, 对象, "profile", 成员->profile);
    yyjson_mut_obj_add_int(文档, 对象, "depth", 深度);
    yyjson_mut_val *角色数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->roles.长度; i++) {
        const 团队角色 *r = (const 团队角色 *)t->roles.项目[i];
        if (strcmp(r->member, 成员->id) == 0) {
            yyjson_mut_val *项 = yyjson_mut_obj(文档);
            加串(文档, 项, "name", r->name);
            加串(文档, 项, "scope", r->scope);
            yyjson_mut_arr_add_val(角色数组, 项);
        }
    }
    yyjson_mut_obj_add_val(文档, 对象, "roles", 角色数组);
    yyjson_mut_val *任务数组 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->tasks.长度; i++) {
        const 团队任务 *任务 = (const 团队任务 *)t->tasks.项目[i];
        if (strcmp(任务->owner, 成员->id) == 0) {
            yyjson_mut_val *项 = yyjson_mut_obj(文档);
            加串(文档, 项, "id", 任务->id);
            加串(文档, 项, "title", 任务->title);
            加串(文档, 项, "status", 任务->status);
            yyjson_mut_arr_add_val(任务数组, 项);
        }
    }
    yyjson_mut_obj_add_val(文档, 对象, "tasks", 任务数组);
    yyjson_mut_arr_add_val(数组, 对象);
    for (size_t i = 0; i < t->members.长度; i++) {
        const 团队成员 *子 = (const 团队成员 *)t->members.项目[i];
        if (子 != 成员 && 子->parent && strcmp(子->parent, 成员->id) == 0) {
            加树节点(文档, 数组, t, 子, 深度 + 1);
        }
    }
}

static int 工具_team_org(插件状态 *状态, const char *工作区,
                        const char *会话, yyjson_val *根,
                        ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    (void)根;
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "goal", t->goal);
    char *领先 = 选举领先者(t);
    if (领先) {
        加串(文档, 对象, "leader", 领先);
        free(领先);
    }
    yyjson_mut_val *节点 = yyjson_mut_arr(文档);
    for (size_t i = 0; i < t->members.长度; i++) {
        const 团队成员 *m = (const 团队成员 *)t->members.项目[i];
        if (m->parent && *m->parent) {
            continue;
        }
        加树节点(文档, 节点, t, m, 0);
    }
    /* 防御：parent 指向不存在成员时也要出现在输出。 */
    for (size_t i = 0; i < t->members.长度; i++) {
        const 团队成员 *m = (const 团队成员 *)t->members.项目[i];
        if (!m->parent || !*m->parent ||
            !查找成员按ID(t, m->parent)) {
            if (m->parent && *m->parent) {
                加树节点(文档, 节点, t, m, 0);
            }
        }
    }
    yyjson_mut_obj_add_val(文档, 对象, "org", 节点);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_claim(插件状态 *状态, const char *工作区,
                         const char *会话, yyjson_val *根,
                         ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *资源 = 串值(根, "resource");
    if (!资源 || !*资源) {
        return 工具错误(输出, "team_claim requires resource");
    }
    const char *类型 = 串值(根, "kind");
    if (!类型 || !*类型) {
        类型 = "owner";
    }
    int64_t until_ms = 整值(根, "ttl_ms", 0);
    if (until_ms > 0) {
        until_ms += 当前毫秒();
    }
    团队声明 *声明 = NULL;
    if (查找声明(t, 资源, &声明)) {
        if (strcmp(声明->owner, m->id) != 0 &&
            (!声明->until_ms || 声明->until_ms > 当前毫秒()) &&
            strcmp(声明->kind, "hold") == 0 &&
            strcmp(类型, "owner") == 0) {
            return 工具错误(输出, "resource %s is held by %s",
                         资源, 声明->owner);
        }
        free(声明->kind);
        free(声明->owner);
        free(声明->note);
        声明->kind = 复制文本(类型);
        声明->owner = 复制文本(m->id);
        声明->note = 复制文本(串值(根, "note"));
        声明->epoch++;
        声明->until_ms = until_ms;
        声明->updated_ms = 当前毫秒();
        if (!声明->kind || !声明->owner || !声明->note) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    } else {
        声明 = 分配清零内存(1, sizeof(*声明));
        if (!声明) {
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
        声明->resource = 复制文本(资源);
        声明->kind = 复制文本(类型);
        声明->owner = 复制文本(m->id);
        声明->epoch = 1;
        声明->until_ms = until_ms;
        声明->note = 复制文本(串值(根, "note"));
        声明->updated_ms = 当前毫秒();
        if (!声明->resource || !声明->kind || !声明->owner ||
            !声明->note || !压入指针向量(&t->claims, 声明)) {
            释放团队声明(声明);
            设置错误(错误, AG_ERR_NOMEM, "out of memory");
            return AG_ERR_NOMEM;
        }
    }
    char *签名文本 = 构建记录签名文本("claim", 资源);
    char *签名 = 签名文本 ? 成员签名(m, 签名文本) : NULL;
    free(签名文本);
    if (签名) {
        复制字符串(声明->sig, 签名, sizeof(声明->sig));
        free(签名);
    }
    if (!保存团队(t, 错误)) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_IO;
    }
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加声明JSON(文档, 对象, 声明);
    return 设置工具JSON(输出, 文档);
}

static int 工具_team_release(插件状态 *状态, const char *工作区,
                           const char *会话, yyjson_val *根,
                           ag_tool_output *输出, ag_error *错误)
{
    (void)工作区;
    (void)会话;
    当前成员定位 定位;
    if (!定位当前成员(状态, 工作区, 会话, &定位) || !定位.团队) {
        return 工具错误(输出, "this session is not a team member");
    }
    团队 *t = 定位.团队;
    团队成员 *m = 定位.成员;
    const char *资源 = 串值(根, "resource");
    if (!资源 || !*资源) {
        return 工具错误(输出, "team_release requires resource");
    }
    团队声明 *声明 = NULL;
    if (!查找声明(t, 资源, &声明)) {
        return 工具错误(输出, "resource is not claimed: %s", 资源);
    }
    bool 强制 = 布值(根, "force", false);
    if (strcmp(声明->owner, m->id) != 0 && !强制) {
        return 工具错误(输出, "resource %s is owned by %s",
                     资源, 声明->owner);
    }
    for (size_t i = 0; i < t->claims.长度; i++) {
        if (t->claims.项目[i] == 声明) {
            memmove(&t->claims.项目[i], &t->claims.项目[i + 1],
                    (t->claims.长度 - i - 1) * sizeof(void *));
            t->claims.长度--;
            break;
        }
    }
    释放团队声明(声明);
    (void)保存团队(t, 错误);
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        return AG_ERR_NOMEM;
    }
    yyjson_mut_val *对象 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 对象);
    加串(文档, 对象, "team", t->id);
    加串(文档, 对象, "resource", 资源);
    yyjson_mut_obj_add_bool(文档, 对象, "released", true);
    return 设置工具JSON(输出, 文档);
}

/* ------------------------------------------------------------------ */
/* runtime-tools 提供者                                                */
/* ------------------------------------------------------------------ */

static const ag_tool_spec 团队工具表[] = {
    {
        .名称 = "team_create",
        .描述 = "Create a team with a goal. Optionally join the current "
                "session as a member (join=true, handle) and/or spawn "
                "internal member sessions via members:[{handle,role,profile,"
                "brief,parent}]. No fixed workflow and no token budget.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"goal\":{\"type\":\"string\"},"
            "\"id\":{\"type\":\"string\"},"
            "\"join\":{\"type\":\"boolean\"},"
            "\"handle\":{\"type\":\"string\"},"
            "\"role\":{\"type\":\"string\"},"
            "\"members\":{\"type\":\"array\",\"items\":{\"type\":\"object\","
            "\"properties\":{\"handle\":{\"type\":\"string\"},"
            "\"role\":{\"type\":\"string\"},\"profile\":{\"type\":\"string\"},"
            "\"brief\":{\"type\":\"string\"},\"parent\":{\"type\":\"string\"}}}}"
            "},\"required\":[\"goal\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_join",
        .描述 = "Join an existing team as a member with a unique handle.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"team\":{\"type\":\"string\"},"
            "\"handle\":{\"type\":\"string\"},"
            "\"role\":{\"type\":\"string\"}},\"required\":[\"handle\"],"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_whoami",
        .描述 = "Return your immutable member id, handle, team, roles, "
                "leader, unread count and open tasks.",
        .参数JSON = "{\"type\":\"object\",\"properties\":{},"
                    "\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_status",
        .描述 = "Return team status: roster, roles, proposals/tally, claims "
                "and leader. `team` is optional for members.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"team\":{\"type\":\"string\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_roster",
        .描述 = "List team members, their handles, parents, roles and "
                "running state.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"team\":{\"type\":\"string\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_say",
        .描述 = "Send a message to another member, role, all members, or "
                "leader. The sender is always your runtime member id. "
                "Supports kinds say/ask/answer/report/status/veto/stop.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"to\":{\"type\":\"string\",\"description\":\"member id/handle, role:<name>, all, or leader\"},"
            "\"text\":{\"type\":\"string\"},"
            "\"kind\":{\"type\":\"string\"},"
            "\"reply_to\":{\"type\":\"string\"}},"
            "\"required\":[\"to\",\"text\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_inbox",
        .描述 = "Read messages addressed to you. By default reads unread "
                "messages and advances your read cursor; peek=true leaves "
                "them unread.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"after_seq\":{\"type\":\"integer\"},"
            "\"limit\":{\"type\":\"integer\"},"
            "\"unread_only\":{\"type\":\"boolean\"},"
            "\"peek\":{\"type\":\"boolean\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_publish",
        .描述 = "Publish or update a shared note on the team blackboard "
                "(kinds fact/artifact/decision/share).",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"key\":{\"type\":\"string\"},"
            "\"kind\":{\"type\":\"string\"},"
            "\"content\":{\"type\":\"string\"}},"
            "\"required\":[\"content\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_read",
        .描述 = "Read a shared note by key.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"key\":{\"type\":\"string\"},\"team\":{\"type\":\"string\"}},"
            "\"required\":[\"key\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_search",
        .描述 = "Search shared notes by key or content substring.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"query\":{\"type\":\"string\"},"
            "\"limit\":{\"type\":\"integer\"},\"team\":{\"type\":\"string\"}},"
            "\"required\":[\"query\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_task_add",
        .描述 = "Create a task on the team board, optionally pre-assigned "
                "to an owner and parent task.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"title\":{\"type\":\"string\"},"
            "\"brief\":{\"type\":\"string\"},"
            "\"owner\":{\"type\":\"string\"},"
            "\"parent\":{\"type\":\"string\"},"
            "\"paths\":{\"type\":\"string\"}},"
            "\"required\":[\"title\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_task_claim",
        .描述 = "Claim a task as yours and mark it in_progress.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"id\":{\"type\":\"string\"}},"
            "\"required\":[\"id\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_task_update",
        .描述 = "Update task status (open/in_progress/blocked/done/"
                "cancelled), note, owner or paths.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"id\":{\"type\":\"string\"},"
            "\"status\":{\"type\":\"string\"},"
            "\"note\":{\"type\":\"string\"},"
            "\"owner\":{\"type\":\"string\"},"
            "\"paths\":{\"type\":\"string\"}},"
            "\"required\":[\"id\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_task_list",
        .描述 = "List team tasks, optionally filtered by status or owner.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"status\":{\"type\":\"string\"},"
            "\"owner\":{\"type\":\"string\"},\"team\":{\"type\":\"string\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_role_claim",
        .描述 = "Claim a named role for yourself (free-form name, optional "
                "scope and parent role).",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"name\":{\"type\":\"string\"},"
            "\"scope\":{\"type\":\"string\"},"
            "\"parent\":{\"type\":\"string\"}},"
            "\"required\":[\"name\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_role_release",
        .描述 = "Release one of your claimed roles.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"name\":{\"type\":\"string\"}},"
            "\"required\":[\"name\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_role_list",
        .描述 = "List all claimed roles in the team.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"team\":{\"type\":\"string\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_spawn",
        .描述 = "Spawn a new internal member with its own hidden session "
                "and identity. Free-form role/profile/brief; no budget.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"handle\":{\"type\":\"string\"},"
            "\"role\":{\"type\":\"string\"},"
            "\"profile\":{\"type\":\"string\"},"
            "\"brief\":{\"type\":\"string\"},"
            "\"parent\":{\"type\":\"string\"}},"
            "\"required\":[\"handle\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_delegate",
        .描述 = "Create a task assigned to a teammate, send them an assign "
                "message and wake them. Supports parent task chaining.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"to\":{\"type\":\"string\"},"
            "\"task\":{\"type\":\"string\"},"
            "\"title\":{\"type\":\"string\"},"
            "\"brief\":{\"type\":\"string\"},"
            "\"parent_task\":{\"type\":\"string\"},"
            "\"paths\":{\"type\":\"string\"}},"
            "\"required\":[\"to\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_propose",
        .描述 = "Create a proposal for team governance or any decision. "
                "Use kind=election with options as candidate handles/ids to "
                "elect a leader; kind=general defaults to yes/no.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"title\":{\"type\":\"string\"},"
            "\"body\":{\"type\":\"string\"},"
            "\"kind\":{\"type\":\"string\"},"
            "\"options\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}}},"
            "\"required\":[\"title\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_vote",
        .描述 = "Vote on a proposal option (choice must be one of its "
                "options). One latest vote per member; reason is recorded.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"proposal\":{\"type\":\"string\",\"description\":\"proposal id\"},"
            "\"choice\":{\"type\":\"string\"},"
            "\"reason\":{\"type\":\"string\"}},"
            "\"required\":[\"proposal\",\"choice\"],"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_proposals",
        .描述 = "List proposals with live tally and any current leader.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"team\":{\"type\":\"string\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_org",
        .描述 = "Show the current organization tree: members nested by "
                "parent, with roles, tasks and leader.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"team\":{\"type\":\"string\"}},"
            "\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_claim",
        .描述 = "Claim or hold a shared resource (kind=owner or hold) with "
                "optional ttl_ms and note; records owner and epoch.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"resource\":{\"type\":\"string\"},"
            "\"kind\":{\"type\":\"string\"},"
            "\"ttl_ms\":{\"type\":\"integer\"},"
            "\"note\":{\"type\":\"string\"}},"
            "\"required\":[\"resource\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
    {
        .名称 = "team_release",
        .描述 = "Release a resource you own (force=true allows takeover).",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{"
            "\"resource\":{\"type\":\"string\"},"
            "\"force\":{\"type\":\"boolean\"}},"
            "\"required\":[\"resource\"],\"additionalProperties\":true}",
        .只读 = true,
        .需要授权 = false,
    },
};

typedef int (*团队工具处理函数)(插件状态 *, const char *, const char *,
                             yyjson_val *, ag_tool_output *, ag_error *);

typedef struct 团队工具分派 {
    const char *名称;
    团队工具处理函数 处理;
} 团队工具分派;

static const 团队工具分派 团队工具分派表[] = {
    {"team_create", 工具_team_create},
    {"team_join", 工具_team_join},
    {"team_whoami", 工具_team_whoami},
    {"team_status", 工具_team_status},
    {"team_roster", 工具_team_status},
    {"team_say", 工具_team_say},
    {"team_inbox", 工具_team_inbox},
    {"team_publish", 工具_team_publish},
    {"team_read", 工具_team_read},
    {"team_search", 工具_team_search},
    {"team_task_add", 工具_team_task_add},
    {"team_task_claim", 工具_team_task_claim},
    {"team_task_update", 工具_team_task_update},
    {"team_task_list", 工具_team_task_list},
    {"team_role_claim", 工具_team_role_claim},
    {"team_role_release", 工具_team_role_release},
    {"team_role_list", 工具_team_role_list},
    {"team_spawn", 工具_team_spawn},
    {"team_delegate", 工具_team_delegate},
    {"team_propose", 工具_team_propose},
    {"team_vote", 工具_team_vote},
    {"team_proposals", 工具_team_proposals},
    {"team_org", 工具_team_org},
    {"team_claim", 工具_team_claim},
    {"team_release", 工具_team_release},
};

static bool 是团队工具名(const char *名称)
{
    if (!名称) {
        return false;
    }
    for (size_t i = 0; i < sizeof(团队工具表) / sizeof(团队工具表[0]); i++) {
        if (strcmp(团队工具表[i].名称, 名称) == 0) {
            return true;
        }
    }
    return false;
}

static size_t 运行时工具数量(void *用户, const char *工作区,
                            const char *会话标识)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态) {
        return 0;
    }
    pthread_mutex_lock(&状态->锁);
    bool 是成员 = 定位当前成员(状态, 工作区, 会话标识, NULL);
    pthread_mutex_unlock(&状态->锁);
    if (是成员) {
        return sizeof(团队工具表) / sizeof(团队工具表[0]);
    }
    /* 非成员会话只看到建队/入队/查询入口，加入后才出现完整协作工具。 */
    return 3;
}

static const ag_tool_spec *运行时工具取(void *用户, const char *工作区,
                                       const char *会话标识, size_t 索引)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态) {
        return NULL;
    }
    pthread_mutex_lock(&状态->锁);
    bool 是成员 = 定位当前成员(状态, 工作区, 会话标识, NULL);
    pthread_mutex_unlock(&状态->锁);
    if (是成员) {
        if (索引 >= sizeof(团队工具表) / sizeof(团队工具表[0])) {
            return NULL;
        }
        return &团队工具表[索引];
    }
    if (索引 == 0) {
        return &团队工具表[0]; /* team_create */
    }
    if (索引 == 1) {
        return &团队工具表[1]; /* team_join */
    }
    if (索引 == 2) {
        return &团队工具表[3]; /* team_status */
    }
    return NULL;
}

static bool 运行时工具拥有(void *用户, const char *工作区,
                          const char *会话标识, const char *工具名称)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !是团队工具名(工具名称)) {
        return false;
    }
    pthread_mutex_lock(&状态->锁);
    bool 是成员 = 定位当前成员(状态, 工作区, 会话标识, NULL);
    pthread_mutex_unlock(&状态->锁);
    if (是成员) {
        return true;
    }
    return strcmp(工具名称, "team_create") == 0 ||
           strcmp(工具名称, "team_join") == 0 ||
           strcmp(工具名称, "team_status") == 0;
}

static int 运行时工具调用(void *用户, const char *工作区,
                          const char *会话标识, const char *工具名称,
                          const char *参数JSON, ag_tool_output *输出,
                          const ag_tool_exec *执行, ag_error *错误)
{
    (void)执行;
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态 || !工具名称 || !输出) {
        设置错误(错误, AG_ERR_INVALID, "invalid team tool call");
        return AG_ERR_INVALID;
    }
    yyjson_doc *文档 = 解析参数文档(参数JSON, 错误);
    if (!文档) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    int 结果码 = AG_ERR_UNSUPPORTED;
    pthread_mutex_lock(&状态->锁);
    当前成员定位 定位;
    bool 是成员 = 定位当前成员(状态, 工作区, 会话标识, &定位);
    for (size_t i = 0; i < sizeof(团队工具分派表) / sizeof(团队工具分派表[0]);
         i++) {
        if (strcmp(团队工具分派表[i].名称, 工具名称) != 0) {
            continue;
        }
        if (strcmp(工具名称, "team_create") != 0 &&
            strcmp(工具名称, "team_join") != 0 &&
            strcmp(工具名称, "team_status") != 0 &&
            strcmp(工具名称, "team_roster") != 0 &&
            strcmp(工具名称, "team_read") != 0 &&
            strcmp(工具名称, "team_search") != 0 &&
            strcmp(工具名称, "team_task_list") != 0 &&
            strcmp(工具名称, "team_role_list") != 0 &&
            strcmp(工具名称, "team_proposals") != 0 &&
            !是成员) {
            结果码 = 工具错误(输出, "this session is not a team member");
            break;
        }
        if (strcmp(工具名称, "team_create") == 0 && 是成员) {
            /* 已经在团队里的会话不允许再建队加入；仍然允许创建其他团队
             * 但 join 由参数决定，当前实现只支持会话属于一个团队。 */
        }
        结果码 = 团队工具分派表[i].处理(
            状态, 工作区, 会话标识, 根, 输出, 错误);
        break;
    }
    pthread_mutex_unlock(&状态->锁);
    yyjson_doc_free(文档);
    return 结果码;
}

static const ag_runtime_tools_ops 运行时工具操作 = {
    .数量 = 运行时工具数量,
    .取 = 运行时工具取,
    .拥有 = 运行时工具拥有,
    .调用 = 运行时工具调用,
};

/* ------------------------------------------------------------------ */
/* 插件应用与清理                                                      */
/* ------------------------------------------------------------------ */

static void 清理团队插件(void *用户)
{
    插件状态 *状态 = (插件状态 *)用户;
    if (!状态) {
        return;
    }
    pthread_mutex_lock(&状态->队列锁);
    状态->停止 = true;
    pthread_cond_broadcast(&状态->队列条件);
    pthread_mutex_unlock(&状态->队列锁);
    if (状态->线程已启动) {
        pthread_join(状态->工作线程, NULL);
        状态->线程已启动 = false;
    }
    /* 队列里可能残留任务。 */
    pthread_mutex_lock(&状态->队列锁);
    调度任务 *任务 = 状态->队列头;
    状态->队列头 = NULL;
    状态->队列尾 = NULL;
    状态->队列数量 = 0;
    pthread_mutex_unlock(&状态->队列锁);
    while (任务) {
        调度任务 *下一个 = 任务->下一个;
        释放调度任务(任务);
        任务 = 下一个;
    }
    for (size_t i = 0; i < 状态->工作区列表.长度; i++) {
        释放工作区团队((工作区团队 *)状态->工作区列表.项目[i]);
    }
    释放指针向量(&状态->工作区列表);
    pthread_cond_destroy(&状态->队列条件);
    pthread_mutex_destroy(&状态->队列锁);
    pthread_mutex_destroy(&状态->锁);
    free(状态);
}

static int 团队插件应用(ag_context 上下文, const char *配置JSON,
                       ag_error *错误)
{
    (void)配置JSON;
    if (!上下文) {
        设置错误(错误, AG_ERR_INVALID, "missing plugin context");
        return AG_ERR_INVALID;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    插件状态 *状态 = 分配清零内存(1, sizeof(*状态));
    if (!状态) {
        释放代理域(域);
        设置错误(错误, AG_ERR_NOMEM, "out of memory");
        return AG_ERR_NOMEM;
    }
    状态->上下文 = 上下文;
    初始化指针向量(&状态->工作区列表);
    if (pthread_mutex_init(&状态->锁, NULL) != 0) {
        free(状态);
        释放代理域(域);
        设置错误(错误, AG_ERR_IO, "cannot initialize team lock");
        return AG_ERR_IO;
    }
    if (pthread_mutex_init(&状态->队列锁, NULL) != 0) {
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        释放代理域(域);
        设置错误(错误, AG_ERR_IO, "cannot initialize team queue lock");
        return AG_ERR_IO;
    }
    if (pthread_cond_init(&状态->队列条件, NULL) != 0) {
        pthread_mutex_destroy(&状态->队列锁);
        pthread_mutex_destroy(&状态->锁);
        free(状态);
        释放代理域(域);
        设置错误(错误, AG_ERR_IO, "cannot initialize team queue condition");
        return AG_ERR_IO;
    }
    int 结果码 = 添加上下文清理(上下文, 清理团队插件, 状态, 错误);
    if (结果码 != AG_OK) {
        清理团队插件(状态);
        释放代理域(域);
        return 结果码;
    }
    状态->接口.操作 = &运行时工具操作;
    状态->接口.状态 = 状态;
    结果码 = 添加上下文接口(上下文, "runtime-tools", &状态->接口, 错误);
    if (结果码 == AG_OK) {
        结果码 = 添加上下文运行时工具提供者(域, "agent.team", 错误);
    }
    if (结果码 == AG_OK) {
        结果码 = 添加上下文动态提示段上下文(
            域, "agent.team.identity", 15, 团队身份提示, 状态, NULL, 错误);
    }
    释放代理域(域);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    结果码 = 添加上下文钩子(上下文, AG_RUNTIME_SESSION_TURN_END_EVENT,
                            回合完成钩子, 状态, 错误);
    if (结果码 != AG_OK) {
        return 结果码;
    }
    if (pthread_create(&状态->工作线程, NULL, 团队工作线程, 状态) != 0) {
        设置错误(错误, AG_ERR_IO, "cannot start team worker");
        return AG_ERR_IO;
    }
    状态->线程已启动 = true;
    return AG_OK;
}

static const char *const 团队依赖[] = {
    "workspace", "agent.domain", "agent.config", "session.runtime", NULL,
};

const ag_plugin_v2 ag_plugin_team = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "agent.team",
    .名称 = "Multi-agent team",
    .版本 = "1.0.0",
    .描述 = "Multi-agent team identities, communication, tasks, roles, "
            "organization and governance primitives.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 团队依赖,
    .应用 = 团队插件应用,
};
