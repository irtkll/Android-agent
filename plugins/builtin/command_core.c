/* 斜杠命令插件：/help /tools /config /compact /fork。 */
#include "agent/kernel.h"
#include "domain.h"

#include "agent/workspace.h"
#include "agent/runtime.h"
#include "插件宿主/util.h"

#include <string.h>

static ag_context 命令插件上下文 = 0;

static int 帮助命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                     ag_buf *输出, ag_error *错误)
{
    (void)代理;
    (void)参数;
    (void)错误;
    缓冲追加字符串(输出, "可用命令：\n");
    for (size_t 索引 = 0; 索引 < 内核命令数量(域); 索引++) {
        const ag_command_spec *命令 = 取命令(域, 索引);
        if (命令) {
            缓冲追加格式(输出, "/%-10s %s\n", 命令->名称,
                           命令->描述 ? 命令->描述 : "");
        }
    }
    return AG_OK;
}

static int 工具命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                     ag_buf *输出, ag_error *错误)
{
    (void)代理;
    (void)参数;
    (void)错误;
    const ag_config *配置 = 取代理配置(命令插件上下文);
    缓冲追加字符串(输出, "已启用工具：\n");
    for (size_t 索引 = 0; 索引 < 内核工具数量(域); 索引++) {
        const ag_tool_spec *规格 = 取工具(域, 索引);
        if (!工具已启用(规格, 配置)) {
            continue;
        }
        缓冲追加格式(输出, "%-14s %s%s\n", 规格->名称,
                       规格->只读 ? "[只读] " : "[修改] ",
                       规格->描述 ? 规格->描述 : "");
    }
    return AG_OK;
}


static int 压缩命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                     ag_buf *输出, ag_error *错误)
{
    (void)域;
    (void)参数;
    int 结果码 = 压缩代理(代理, 错误);
    if (结果码 == AG_OK) {
        缓冲追加字符串(输出, "会话已压缩。\n");
    }
    return 结果码;
}

static int 分叉命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                     ag_buf *输出, ag_error *错误)
{
    (void)域;
    char 路径[4096];
    int 结果码 = 分叉代理(代理, 参数, 路径, sizeof(路径), 错误);
    if (结果码 == AG_OK) {
        缓冲追加格式(输出, "已分叉到：%s\n", 路径);
    }
    return 结果码;
}

static int 配置命令(ag_agent_domain *域, ag_agent *代理, const char *参数,
                     ag_buf *输出, ag_error *错误)
{
    (void)代理;
    (void)参数;
    (void)错误;
    const ag_config *配置 = 取代理配置(命令插件上下文);
    if (!配置) {
        return AG_ERR_INVALID;
    }
    缓冲追加格式(输出,
                   "base_url: %s\nmodel:    %s\nworkspace: %s\n"
                   "provider: %s\nloop:     %s\nsession:  %s\nmode:     %s\n"
                   "api_key:  %s\n",
                   配置->基础地址 ? 配置->基础地址 : "",
                   配置->模型 ? 配置->模型 : "",
                   运行时工作区或插件(命令插件上下文),
                   配置->提供者名称 ? 配置->提供者名称 : "",
                   配置->代理循环名称 ? 配置->代理循环名称 : "",
                   配置->会话名称 ? 配置->会话名称 : "",
                   配置->工作模式 ? 配置->工作模式 : "auto",
                   配置->接口密钥 && *配置->接口密钥 ? "(set)" : "(empty)");
    return AG_OK;
}

static const ag_command_spec 命令列表[] = {
    {.名称 = "help", .描述 = "列出命令", .执行 = 帮助命令},
    {.名称 = "tools", .描述 = "列出当前可用工具", .执行 = 工具命令},
    {.名称 = "config", .描述 = "显示当前配置", .执行 = 配置命令},
    {.名称 = "compact", .描述 = "压缩当前会话日志", .执行 = 压缩命令},
    {.名称 = "fork", .描述 = "分叉当前会话，参数为名称", .执行 = 分叉命令},
};

static ag_context 命令插件上下文;

static void 清除命令插件上下文(void *用户)
{
    if (命令插件上下文 == (ag_context)(uintptr_t)用户) {
        命令插件上下文 = 0;
    }
}

static int 命令插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    命令插件上下文 = 上下文;
    int 结果码 = 添加上下文清理(上下文, 清除命令插件上下文,
                                 (void *)(uintptr_t)上下文, 错误);
    if (结果码 != AG_OK) {
        命令插件上下文 = 0;
        return 结果码;
    }
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    for (size_t 索引 = 0; 索引 < sizeof(命令列表) / sizeof(命令列表[0]);
         索引++) {
        结果码 = 添加上下文命令(域, &命令列表[索引], 错误);
        if (结果码 != AG_OK) {
            释放代理域(域);
            return 结果码;
        }
    }
    释放代理域(域);
    return AG_OK;
}

const ag_plugin_v2 ag_plugin_command_core = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "command.core",
    .名称 = "Core commands",
    .版本 = "1.0.0",
    .描述 = "Slash commands for help, tools, and config.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 代理域依赖,
    .应用 = 命令插件应用,
};
