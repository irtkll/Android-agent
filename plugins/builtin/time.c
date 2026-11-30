#include "agent/kernel.h"
#include "domain.h"
#include "tool_common.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static const ag_tool_spec 时间工具表[] = {
    {
        .名称 = "time_now",
        .描述 = "Return the current local time, UTC time, and Unix timestamp.",
        .参数JSON =
            "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
        .只读 = true,
        .需要授权 = false,
    },
};

static int 当前时间(void *状态, const char *参数JSON, ag_tool_output *输出,
                    const ag_tool_exec *执行, ag_error *错误)
{
    (void)状态;
    (void)参数JSON;
    (void)执行;
    (void)错误;
    time_t 时间戳 = time(NULL);
    struct tm 本地时间;
    struct tm UTC时间;
    localtime_r(&时间戳, &本地时间);
    gmtime_r(&时间戳, &UTC时间);
    char 本地时间文本[64];
    char UTC文本[64];
    strftime(本地时间文本, sizeof(本地时间文本), "%Y-%m-%dT%H:%M:%S%z", &本地时间);
    strftime(UTC文本, sizeof(UTC文本), "%Y-%m-%dT%H:%M:%SZ", &UTC时间);
    char *文本 = 格式化输出("local: %s\nutc: %s\nunix: %lld\n", 本地时间文本, UTC文本,
                            (long long)时间戳);
    if (!文本) {
        return AG_ERR_NOMEM;
    }
    工具文本(输出, 文本);
    return AG_OK;
}

static int 时间插件应用(ag_context 上下文, const char *配置JSON,
                         ag_error *错误)
{
    (void)配置JSON;
    ag_agent_domain *域 = 获取代理域(上下文, 错误);
    if (!域) {
        return 错误 && 错误->代码 ? 错误->代码 : AG_ERR_UNSUPPORTED;
    }
    int 结果码 = 添加上下文工具(域, &时间工具表[0], 当前时间, NULL, 错误);
    释放代理域(域);
    return 结果码;
}

const ag_plugin_v2 ag_plugin_time = {
    .ABI版本 = AG_PLUGIN_ABI_VERSION,
    .标识 = "tools.time",
    .名称 = "Clock",
    .版本 = "2.0.0",
    .描述 = "Current time.",
    .配置模式JSON =
        "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":true}",
    .依赖 = 代理域依赖,
    .应用 = 时间插件应用,
};
