/* frontend.android 的工作区切换：校验目录、更新 workspace 服务、
 * 重建空闲会话并恢复失败时的旧工作区。 */
#include "frontend_internal.h"

#include "agent/workspace.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void 记录工作区日志(const char *阶段, const char *路径,
                            const ag_error *错误)
{
    fprintf(stderr, "set_workspace %s path=%s error=%s\n", 阶段,
            路径 ? 路径 : "-",
            错误 && 错误->消息[0] ? 错误->消息 : strerror(errno));
}

/* 外部存储上的 access(W_OK) 并不可靠（FUSE 与 scoped storage 的权限
 * 模型不同）；直接创建 .agent 和一个临时文件，和后续真正的写入路径一致。 */
static bool 准备工作区目录(const char *路径, ag_error *错误)
{
    char 元数据[PATH_MAX];
    if (snprintf(元数据, sizeof(元数据), "%s/.agent", 路径) >=
        (int)sizeof(元数据)) {
        设置错误(错误, AG_ERR_LIMIT, "workspace path too long");
        return false;
    }
    if (!创建目录(元数据, 错误)) {
        return false;
    }
    char 探测[PATH_MAX];
    if (snprintf(探测, sizeof(探测), "%s/.workspace-probe-%ld", 元数据,
                  (long)getpid()) >= (int)sizeof(探测)) {
        设置错误(错误, AG_ERR_LIMIT, "workspace path too long");
        return false;
    }
    int 描述符 = open(探测, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (描述符 < 0) {
        设置错误(错误, AG_ERR_IO, "open %s: %s", 探测, strerror(errno));
        return false;
    }
    close(描述符);
    unlink(探测);
    return true;
}

void 回复工作区信息(uint64_t 标识)
{
    yyjson_mut_doc *文档 = yyjson_mut_doc_new(NULL);
    if (!文档) {
        回复错误(标识, "out of memory");
        return;
    }
    yyjson_mut_val *根 = yyjson_mut_obj(文档);
    yyjson_mut_doc_set_root(文档, 根);
    yyjson_mut_obj_add_strcpy(文档, 根, "workspace", 前端.工作区);
    yyjson_mut_obj_add_strcpy(文档, 根, "active_session",
                               前端.活动会话);
    yyjson_mut_obj_add_bool(文档, 根, "busy", 运行时任意运行中());
    size_t 会话数 = 0;
    char 目录[PATH_MAX];
    if (snprintf(目录, sizeof(目录), "%s/.agent/sessions", 前端.工作区) <
        (int)sizeof(目录)) {
        DIR *句柄 = opendir(目录);
        if (句柄) {
            struct dirent *项目;
            while ((项目 = readdir(句柄)) != NULL) {
                size_t 长度 = strlen(项目->d_name);
                if (长度 > 6 && strcmp(项目->d_name + 长度 - 6,
                                        ".jsonl") == 0) {
                    会话数++;
                }
            }
            closedir(句柄);
        }
    }
    yyjson_mut_obj_add_uint(文档, 根, "sessions", 会话数);
    size_t 长度 = 0;
    char *JSON = yyjson_mut_write(文档, YYJSON_WRITE_NOFLAG, &长度);
    yyjson_mut_doc_free(文档);
    if (!JSON) {
        回复错误(标识, "out of memory");
        return;
    }
    回复字符串(标识, JSON);
    free(JSON);
}

void 处理工作区(uint64_t 标识, yyjson_val *参数)
{
    const char *路径 = 取字符串(参数, "path");
    if (!路径 || !*路径) {
        回复布尔(标识, false);
        return;
    }
    struct stat 信息;
    char 真实[PATH_MAX];
    ag_error 错误;
    清空错误(&错误);    if (stat(路径, &信息) != 0) {
        记录工作区日志("stat", 路径, &错误);
        回复布尔(标识, false);
        return;
    }
    if (!S_ISDIR(信息.st_mode)) {
        设置错误(&错误, AG_ERR_INVALID, "not a directory");
        记录工作区日志("stat", 路径, &错误);
        回复布尔(标识, false);
        return;
    }
    if (!realpath(路径, 真实)) {
        记录工作区日志("realpath", 路径, &错误);
        回复布尔(标识, false);
        return;
    }
    if (!准备工作区目录(真实, &错误)) {
        记录工作区日志("probe", 真实, &错误);
        回复布尔(标识, false);
        return;
    }
    if (strcmp(前端.工作区, 真实) == 0) {
        回复布尔(标识, 确保活动会话());
        return;
    }
    char 旧工作区[PATH_MAX];
    char 旧会话[AG_SESSION_ID_MAX];
    snprintf(旧工作区, sizeof(旧工作区), "%s", 前端.工作区);
    复制字符串(旧会话, 前端.活动会话, sizeof(旧会话));
    if (运行时任意运行中()) {
        /* 已有会话在后台运行时只切换前台工作区，不动正在运行的会话。
         * 新工作区暂时没有活动会话时仍要返回成功；发送第一条消息时
         * 会由确保活动会话创建它，否则切项目会“失败但实际已切走”。 */
        清空错误(&错误);
        if (更新工作区(前端.上下文, 真实, &错误) != AG_OK) {
            记录工作区日志("update-running", 真实, &错误);
            回复布尔(标识, false);
            return;
        }
        snprintf(前端.工作区, sizeof(前端.工作区), "%s", 真实);
        前端.活动会话[0] = '\0';
        (void)确保活动会话();
        ag_error 保存错误;
        清空错误(&保存错误);
        (void)保存配置(&前端.配置, 前端.配置路径, &保存错误);
        回复布尔(标识, true);
        return;
    }
    清空错误(&错误);
    if (运行时重建空闲(&错误) != AG_OK) {
        记录工作区日志("rebuild", 真实, &错误);
        回复布尔(标识, false);
        return;
    }
    卸载工作区动态插件();
    bool 成功 = 更新工作区(前端.上下文, 真实, &错误) == AG_OK;
    if (!成功) {
        记录工作区日志("update", 真实, &错误);
    }
    if (成功) {
        加载工作区动态插件();
        snprintf(前端.工作区, sizeof(前端.工作区), "%s", 真实);
        前端.活动会话[0] = '\0';
        成功 = 确保活动会话();
        if (!成功) {
            fprintf(stderr, "set_workspace ensure-session path=%s failed\n",
                    真实);
        }
    }
    if (!成功) {
        卸载工作区动态插件();
        ag_error 恢复错误;
        清空错误(&恢复错误);
        (void)更新工作区(前端.上下文, 旧工作区, &恢复错误);
        加载工作区动态插件();
        snprintf(前端.工作区, sizeof(前端.工作区), "%s", 旧工作区);
        复制字符串(前端.活动会话, 旧会话, sizeof(前端.活动会话));
        确保活动会话();
        fprintf(stderr, "set_workspace rollback path=%s\n", 旧工作区);
        回复布尔(标识, false);
        return;
    }
    ag_error 保存错误;
    清空错误(&保存错误);
    (void)保存配置(&前端.配置, 前端.配置路径, &保存错误);
    回复布尔(标识, true);
}

