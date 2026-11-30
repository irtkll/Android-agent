/* agent.config 远端编解码契约测试：get/set/未知方法。 */
#include "remote_codec.h"
#include "test_common.h"

#include <string.h>
#include <yyjson.h>

static ag_config 测试配置;
static int 设置次数;

static const ag_config *假配置取(void *状态)
{
    (void)状态;
    return &测试配置;
}

static int 假配置设置(void *状态, const ag_config *配置, ag_error *错误)
{
    (void)状态;
    (void)错误;
    设置次数++;
    free(测试配置.模型);
    测试配置.模型 = 复制文本(配置 && 配置->模型 ? 配置->模型 : "");
    return 测试配置.模型 ? AG_OK : AG_ERR_NOMEM;
}

static int 假添加检查(void *状态, ag_agent_config_check_fn 检查,
                    void *用户, ag_error *错误)
{
    (void)状态;
    (void)检查;
    (void)用户;
    (void)错误;
    return AG_OK;
}

static void 假移除检查(void *状态, void *用户)
{
    (void)状态;
    (void)用户;
}

static const ag_agent_config_ops 假配置操作 = {
    .取 = 假配置取,
    .设置 = 假配置设置,
    .添加检查 = 假添加检查,
    .移除检查 = 假移除检查,
};

static ag_agent_config_binding 假配置绑定 = {
    .操作 = &假配置操作,
    .状态 = NULL,
};

static const void *假取接口(void *用户, const char *接口标识)
{
    (void)用户;
    return strcmp(接口标识, "agent.config") == 0 ? &假配置绑定 : NULL;
}

static int 调用(远端服务环境 *环境, const char *方法, const char *主体,
              ag_buf *响应, ag_error *错误)
{
    return 远端服务_分发(环境, "test", "agent.config", 方法, 主体,
                        主体 ? strlen(主体) : 2, 响应, 错误);
}

int main(void)
{
    初始化配置(&测试配置);
    配置默认值(&测试配置);
    free(测试配置.模型);
    测试配置.模型 = 复制文本("before");

    远端服务环境 环境;
    远端服务_初始化(&环境, NULL, 假取接口, NULL, NULL);
    ag_error 错误;
    清空错误(&错误);
    ag_buf 响应;
    初始化缓冲(&响应);

    CHECK(调用(&环境, "get", "{}", &响应, &错误) == AG_OK);
    yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
    CHECK(文档 != NULL);
    const char *模型 = yyjson_get_str(
        yyjson_obj_get(yyjson_doc_get_root(文档), "model"));
    CHECK(模型 != NULL && strcmp(模型, "before") == 0);
    yyjson_doc_free(文档);
    释放缓冲(&响应);

    初始化缓冲(&响应);
    const char *设置文本 = "{\"model\":\"after\",\"api_key\":\"k\"}";
    CHECK(调用(&环境, "set", 设置文本, &响应, &错误) == AG_OK);
    CHECK(设置次数 == 1);
    CHECK_STR_EQ(测试配置.模型, "after");
    释放缓冲(&响应);

    初始化缓冲(&响应);
    CHECK(调用(&环境, "nope", "{}", &响应, &错误) == AG_ERR_UNSUPPORTED);
    释放缓冲(&响应);

    释放配置(&测试配置);
    printf("test_remote_config: ok\n");
    return 0;
}
