#include "test_host_api.h"

#include "test_common.h"

#include "agent/plugin.h"
#include "插件宿主/util.h"
#include "test_coroutine.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <yyjson.h>

#ifndef AGENT_TEST_CORE_PLUGIN
#define AGENT_TEST_CORE_PLUGIN "libagent_plugin_core.so"
#endif
#ifndef AGENT_TEST_DEVICE_PLUGIN
#define AGENT_TEST_DEVICE_PLUGIN "libagent_plugin_tools_device.so"
#endif
#ifndef AGENT_TEST_DEVICE_CONTROL_PLUGIN
#define AGENT_TEST_DEVICE_CONTROL_PLUGIN \
    "libagent_test_device_control_plugin.so"
#endif
#ifndef AGENT_TEST_HOST_RUNNER
#define AGENT_TEST_HOST_RUNNER ""
#endif
#ifndef AGENT_TEST_UIAUTO_JAR
#define AGENT_TEST_UIAUTO_JAR "app/src/main/assets/aa-uiauto.jar"
#endif

static int 调用远端工具(const char *名称, const char *参数, int *状态,
                      ag_error *错误, char **输出)
{
    char 请求[4096];
    snprintf(请求, sizeof(请求), "{\"name\":\"%s\",\"args\":%s}", 名称,
            参数 ? 参数 : "{}");
    ag_buf 响应;
    初始化缓冲(&响应);
    清空错误(错误);
    int 结果 = 进程插件_调用方法("agent.core", "agent.domain",
                                  "call_tool", 请求, strlen(请求),
                                  &响应, 60000, 错误);
    *输出 = NULL;
    if (结果 != AG_OK) {
        释放缓冲(&响应);
        return 结果;
    }
    yyjson_doc *文档 = yyjson_read(响应.数据, 响应.长度, 0);
    释放缓冲(&响应);
    if (!文档) {
        return AG_ERR_INVALID;
    }
    yyjson_val *根 = yyjson_doc_get_root(文档);
    *状态 = (int)yyjson_get_sint(yyjson_obj_get(根, "status"));
    yyjson_val *文本 = yyjson_obj_get(根, "text");
    if (yyjson_is_str(文本)) {
        *输出 = strdup(yyjson_get_str(文本));
    }
    yyjson_doc_free(文档);
    return AG_OK;
}

static bool 写文本(const char *路径, const char *内容, mode_t 模式)
{
    FILE *文件 = fopen(路径, "wb");
    if (!文件) {
        return false;
    }
    bool 成功 = fwrite(内容, 1, strlen(内容), 文件) == strlen(内容);
    fclose(文件);
    if (成功 && 模式) {
        成功 = chmod(路径, 模式) == 0;
    }
    return 成功;
}

static bool 写二进制(const char *路径, const void *数据, size_t 长度,
                     mode_t 模式)
{
    FILE *文件 = fopen(路径, "wb");
    if (!文件) {
        return false;
    }
    bool 成功 = fwrite(数据, 1, 长度, 文件) == 长度;
    fclose(文件);
    if (成功 && 模式) {
        成功 = chmod(路径, 模式) == 0;
    }
    return 成功;
}

static const unsigned char 像素PNG[] = {
    0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
    0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
    0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
    0x89, 0x00, 0x00, 0x00, 0x0a, 'I', 'D', 'A', 'T',
    0x78, 0x9c, 0x63, 0x00, 0x01, 0x00, 0x00, 0x05,
    0x00, 0x01, 0x0d, 0x0a, 0x2d, 0xb4, 0x00, 0x00,
    0x00, 0x00, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60,
    0x82,
};

static const char 假UI[] =
    "<?xml version='1.0' encoding='UTF-8' standalone='yes' ?>\n"
    "<hierarchy rotation=\"0\">\n"
    "<node index=\"0\" text=\"\" resource-id=\"\" class=\"android.widget.FrameLayout\" "
    "package=\"com.example\" content-desc=\"\" clickable=\"false\" enabled=\"true\" "
    "focused=\"false\" scrollable=\"false\" long-clickable=\"false\" bounds=\"[0,0][1080,2400]\">\n"
    "<node index=\"1\" text=\"设置\" resource-id=\"com.example:id/settings\" "
    "class=\"android.widget.TextView\" package=\"com.example\" content-desc=\"\" "
    "clickable=\"false\" enabled=\"true\" focused=\"false\" scrollable=\"false\" "
    "long-clickable=\"false\" bounds=\"[100,200][300,400]\" />\n"
    "<node index=\"2\" text=\"搜索\" resource-id=\"com.example:id/search\" "
    "class=\"android.widget.EditText\" package=\"com.example\" content-desc=\"\" "
    "clickable=\"true\" enabled=\"true\" focused=\"true\" scrollable=\"false\" "
    "long-clickable=\"false\" bounds=\"[100,500][900,600]\" />\n"
    "<node index=\"3\" text=\"\" resource-id=\"\" class=\"android.widget.Button\" "
    "package=\"com.example\" content-desc=\"确定\" clickable=\"true\" enabled=\"true\" "
    "focused=\"false\" scrollable=\"false\" long-clickable=\"false\" "
    "bounds=\"[400,800][600,900]\" />\n"
    "</node></hierarchy>\n";

static const char 假信息[] =
    "model=Fake Phone\n"
    "brand=Fake\n"
    "android=15\n"
    "sdk=35\n"
    "size=Physical size: 1080x2400;\n"
    "density=Physical density: 480;\n"
    "focus=mCurrentFocus=Window{com.example};\n"
    "battery=level: 90;\n";

static bool 解析输入框坐标(const char *JSON, int *x, int *y)
{
    const char *编辑 = JSON ? strstr(JSON, "android.widget.EditText") : NULL;
    const char *边界 = 编辑 ? strstr(编辑, "bounds=") : NULL;
    if (!边界) {
        return false;
    }
    int 左 = 0, 上 = 0, 右 = 0, 下 = 0;
    if (sscanf(边界, "bounds=%d,%d,%d,%d", &左, &上, &右, &下) != 4 ||
        右 <= 左 || 下 <= 上) {
        return false;
    }
    *x = (左 + 右) / 2;
    *y = (上 + 下) / 2;
    return true;
}

static int 测试主体(void *参数)
{
    (void)参数;
    char 临时[] = "/tmp/agent-device-XXXXXX";
    if (!mkdtemp(临时)) {
        fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    char 工作区[PATH_MAX];
    snprintf(工作区, sizeof(工作区), "%s/workspace", 临时);
    CHECK(创建目录(工作区, NULL));
    char 脚本[PATH_MAX];
    char 日志[PATH_MAX];
    char 信息[PATH_MAX];
    char UI[PATH_MAX];
    char PNG[PATH_MAX];
    char 浮窗标记[PATH_MAX];
    snprintf(脚本, sizeof(脚本), "%s/fake-adb", 临时);
    snprintf(日志, sizeof(日志), "%s/adb.log", 临时);
    snprintf(信息, sizeof(信息), "%s/info.txt", 临时);
    snprintf(UI, sizeof(UI), "%s/ui.xml", 临时);
    snprintf(PNG, sizeof(PNG), "%s/screen.png", 临时);
    snprintf(浮窗标记, sizeof(浮窗标记), "%s/floating", 临时);
    CHECK(写文本(信息, 假信息, 0));
    CHECK(写文本(UI, 假UI, 0));
    CHECK(写二进制(PNG, 像素PNG, sizeof(像素PNG), 0));
    struct stat 助手信息;
    long long 助手大小 = 0;
    if (stat(AGENT_TEST_UIAUTO_JAR, &助手信息) == 0 &&
        助手信息.st_size > 1024) {
        助手大小 = (long long)助手信息.st_size;
    }
    char 脚本文本[8192];
    snprintf(脚本文本, sizeof(脚本文本),
             "#!/bin/sh\n"
             "printf '%%s\\n' \"$*\" >> '%s'\n"
             "case \"$*\" in\n"
             "  *exec-out*screencap*) cat '%s' ;;\n"
             "  *uiautomator*dump*) cat '%s' ;;\n"
             "  *dumpsys*window*windows*) "
             "if [ -f '%s' ]; then printf '  Window #1 "
             "Window{1 u0 dev.androidagent/dev.androidagent."
             "NativeAgentActivity}:\\n    Frames: parent=[100,900]"
             "[500,1300] display=[0,0][1080,2400] frame=[100,900]"
             "[500,1300]\\n'; else printf '  Window #1 "
             "Window{1 u0 dev.androidagent/dev.androidagent."
             "NativeAgentActivity}:\\n    Frames: parent=[0,0]"
             "[1080,2400] display=[0,0][1080,2400] frame=[0,0]"
             "[1080,2400]\\n'; fi ;;\n"
             "  *getprop*) cat '%s' ;;\n"
             "  *base64*) printf '%%lld\\n' %lld ;;\n"
             "  *wm*size*) printf 'Physical size: 1080x2400\\n' ;;\n"
             "  *setsid*) printf 'pid=4242\\nlog=/data/local/tmp/"
             "agent-shell-test.log\\n' ;;\n"
             "  *pm*list*packages*) printf 'package:com.example.one\\n"
             "package:com.example.two\\n' ;;\n"
             "  *) : ;;\n"
             "esac\n",
             日志, PNG, UI, 浮窗标记, 信息, 助手大小);
    CHECK(写文本(脚本, 脚本文本, 0700));

    ag_error 错误;
    清空错误(&错误);
    if (AGENT_TEST_HOST_RUNNER[0]) {
        setenv("PLUGIN_HOST_RUNNER", AGENT_TEST_HOST_RUNNER, 1);
    }
    CHECK(初始化插件运行时(&错误) == AG_OK);
    CHECK(进程插件_注册调度(&错误) == AG_OK);
    ag_config 配置;
    初始化配置(&配置);
    配置默认值(&配置);
    CHECK(设置进程配置(&配置, &代理配置操作, &错误) == AG_OK);

    const char *真实 = getenv("AGENT_TEST_DEVICE_REAL");
    const char *访问后端 = getenv("AGENT_TEST_DEVICE_BACKEND");
    bool 访问模式 = 访问后端 && strcmp(访问后端, "accessibility") == 0;
    char 设备配置[2048];
    if (真实 && *真实) {
        const char *序列 = getenv("AGENT_TEST_DEVICE_SERIAL");
        if (!序列 || !*序列) {
            序列 = "100.88.189.89:5555";
        }
        if (strcmp(真实, "tcp") == 0) {
            const char *密钥 = getenv("AGENT_TEST_DEVICE_KEY");
            if (!密钥 || !*密钥) {
                密钥 = "/home/asd/.android/adbkey";
            }
            snprintf(设备配置, sizeof(设备配置),
                     "{\"backend\":\"adb\",\"adb_mode\":\"tcp\","
                     "\"serial\":\"%s\",\"adb_key\":\"%s\","
                     "\"allow_shell\":true}",
                     序列, 密钥);
        } else {
            snprintf(设备配置, sizeof(设备配置),
                     "{\"backend\":\"adb\",\"adb_mode\":\"binary\","
                     "\"adb\":\"adb\",\"serial\":\"%s\","
                     "\"allow_shell\":true}",
                     序列);
        }
    } else if (访问模式) {
        snprintf(设备配置, sizeof(设备配置),
                 "{\"backend\":\"accessibility\",\"allow_shell\":true}");
    } else {
        snprintf(设备配置, sizeof(设备配置),
                 "{\"backend\":\"adb\",\"adb_mode\":\"binary\","
                 "\"adb\":\"%s\",\"serial\":\"fake-serial\","
                 "\"allow_shell\":true}", 脚本);
    }
    char 核心配置[PATH_MAX + 32];
    snprintf(核心配置, sizeof(核心配置), "{\"path\":\"%s\"}", 工作区);
    bool 有前端 = !真实 || !*真实;
    ag_process_plugin_spec 条目[3];
    size_t 条目数量 = 0;
    条目[条目数量++] = (ag_process_plugin_spec){
        .路径 = AGENT_TEST_CORE_PLUGIN,
        .期望标识 = "agent.core",
    };
    条目[条目数量++] = (ag_process_plugin_spec){
        .路径 = AGENT_TEST_DEVICE_PLUGIN,
        .期望标识 = "tools.device",
    };
    if (有前端) {
        条目[条目数量++] = (ag_process_plugin_spec){
            .路径 = AGENT_TEST_DEVICE_CONTROL_PLUGIN,
            .期望标识 = "frontend.android",
        };
    }
    if (批量注册进程插件(条目, 条目数量, &错误) != AG_OK) {
        fprintf(stderr, "device: batch register failed: %s\n", 错误.消息);
        return 1;
    }
    if (启用插件("agent.core", 核心配置, &错误) != AG_OK ||
        启用插件("tools.device", 设备配置, &错误) != AG_OK) {
        fprintf(stderr, "device: enable failed: %s\n", 错误.消息);
        return 1;
    }
    if (有前端) {
        char 前端配置[PATH_MAX + 64];
        snprintf(前端配置, sizeof(前端配置), "{\"png\":\"%s\"}", PNG);
        if (启用插件("frontend.android", 前端配置, &错误) != AG_OK) {
            fprintf(stderr, "device: enable frontend failed: %s\n",
                    错误.消息);
            return 1;
        }
    }

    int 状态 = AG_ERR_IO;
    char *输出 = NULL;
    CHECK(调用远端工具("device_info", "{}", &状态, &错误, &输出) == AG_OK);
    if (状态 != AG_OK) {
        fprintf(stderr, "device_info status=%d out=%s err=%s\n", 状态,
                输出 ? 输出 : "(null)", 错误.消息);
    }
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL);
    if (真实 && *真实) {
        CHECK(strstr(输出, "backend: adb") != NULL);
        CHECK(strstr(输出, "size:") != NULL);
    } else if (访问模式) {
        CHECK(strstr(输出, "accessibility") != NULL);
        CHECK(strstr(输出, "Fake Accessibility") != NULL);
        CHECK(strstr(输出, "activity: com.example.MainActivity") != NULL);
    } else {
        CHECK(strstr(输出, "Fake Phone") != NULL);
    }
    free(输出);

    CHECK(调用远端工具("device_ui", "{}", &状态, &错误, &输出) == AG_OK);
    if (状态 != AG_OK) {
        fprintf(stderr, "device_ui status=%d out=%s err=%s\n", 状态,
                输出 ? 输出 : "(null)", 错误.消息);
    }
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL && strstr(输出, "bounds=") != NULL);
    free(输出);

    CHECK(调用远端工具("device_apps", "{\"third_party\":true}",
                        &状态, &错误, &输出) == AG_OK);
    CHECK(状态 == AG_OK);
    CHECK(输出 != NULL);
    if (真实 && *真实) {
        CHECK(strstr(输出, "package(s)") != NULL);
    } else {
        CHECK(strstr(输出, "com.example.one") != NULL);
    }
    free(输出);

    CHECK(调用远端工具("device_screenshot", "{\"name\":\"test\"}",
                        &状态, &错误, &输出) == AG_OK);
    if (状态 != AG_OK) {
        fprintf(stderr, "device_screenshot status=%d out=%s err=%s\n", 状态,
                输出 ? 输出 : "(null)", 错误.消息);
    }
    CHECK(状态 == AG_OK);
    if (!输出 || !strstr(输出, "\"path\"")) {
        fprintf(stderr, "device_screenshot out=%s err=%s\n",
                输出 ? 输出 : "(null)", 错误.消息);
    }
    CHECK(输出 != NULL && strstr(输出, "\"path\"") != NULL);
    free(输出);

    if (有前端) {
        CHECK(调用远端工具("device_virtual", "{\"action\":\"state\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK);
        CHECK(输出 != NULL && strstr(输出, "\"display_id\":42") != NULL);
        free(输出);

        CHECK(调用远端工具(
                  "device_virtual",
                  "{\"action\":\"screenshot\",\"attach\":true}",
                  &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK);
        CHECK(输出 != NULL && strstr(输出, "fake-virtual.jpg") != NULL);
        CHECK(输出 != NULL && strstr(输出, "\"attach\":true") != NULL);
        free(输出);

        CHECK(调用远端工具("device_virtual", "{\"action\":\"close\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK);
        free(输出);

        CHECK(调用远端工具(
                  "device_play_sound",
                  "{\"source\":\"tone\",\"frequency_hz\":880,"
                  "\"duration_ms\":100}", &状态, &错误, &输出) == AG_OK);
        if (状态 != AG_OK) {
            fprintf(stderr, "device_play_sound status=%d out=%s err=%s\n",
                    状态, 输出 ? 输出 : "(null)", 错误.消息);
        }
        CHECK(状态 == AG_OK);
        CHECK(输出 != NULL && strstr(输出, "\"ok\":true") != NULL);
        free(输出);
    }

    if (真实 && *真实) {
        /* 回归：多段 shell 输出和 device_open 曾经被 NUL 吞掉，返回体里
         * 还可能夹带工具自身的 JSON。 */
        CHECK(调用远端工具(
                  "device_shell",
                  "{\"command\":\"id; getprop ro.product.model; wm size\"}",
                  &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\\u0000") == NULL);
        CHECK(strstr(输出, "\"action\":\"shell\"") != NULL);
        CHECK(strstr(输出, "\"stdout\"") != NULL);
        free(输出);
        CHECK(调用远端工具("device_open",
                            "{\"package\":\"com.android.settings\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\\u0000") == NULL);
        CHECK(strstr(输出, "\"action\":\"open\"") != NULL);
        free(输出);

        /* 可选真机 IME 注入测试：AGENT_TEST_DEVICE_IME=1 时打开本 App，
         * 从 device_ui 解析输入框中心，走 input_backend=ime 写入中文并读回。
         * 设备当时不在本 App 前台时跳过，避免把文本打进别的应用。 */
        if (getenv("AGENT_TEST_DEVICE_IME")) {
            CHECK(调用远端工具("device_open",
                                "{\"package\":\"dev.androidagent\"}",
                                &状态, &错误, &输出) == AG_OK);
            CHECK(状态 == AG_OK && 输出 != NULL);
            free(输出);
            CHECK(调用远端工具("device_wait", "{\"ms\":1500}",
                                &状态, &错误, &输出) == AG_OK);
            CHECK(状态 == AG_OK);
            free(输出);
            CHECK(调用远端工具("device_ui", "{}",
                                &状态, &错误, &输出) == AG_OK);
            CHECK(状态 == AG_OK && 输出 != NULL);
            int 输入X = 0, 输入Y = 0;
            bool 有输入框 = 输出 &&
                            strstr(输出, "package=dev.androidagent") != NULL &&
                            解析输入框坐标(输出, &输入X, &输入Y);
            if (!有输入框) {
                fprintf(stderr,
                        "IME test skipped: dev.androidagent is not the "
                        "foreground UI or has no EditText\n");
                free(输出);
            } else {
                free(输出);
                char 参数[256];
                snprintf(参数, sizeof(参数),
                         "{\"text\":\"IME桥测试\",\"replace\":true,"
                         "\"input_backend\":\"ime\",\"x\":%d,\"y\":%d}",
                         输入X, 输入Y);
                CHECK(调用远端工具("device_type", 参数,
                                    &状态, &错误, &输出) == AG_OK);
                if (状态 != AG_OK || !输出 ||
                    strstr(输出, "\"input_backend\":\"ime\"") == NULL ||
                    strstr(输出, "\"verified\":true") == NULL) {
                    fprintf(stderr, "IME test: type failed: %s\n",
                            输出 ? 输出 : "(null)");
                }
                CHECK(状态 == AG_OK && 输出 != NULL);
                CHECK(strstr(输出, "\"input_backend\":\"ime\"") != NULL);
                CHECK(strstr(输出, "\"verified\":true") != NULL);
                free(输出);
                CHECK(调用远端工具("device_ui", "{}",
                                    &状态, &错误, &输出) == AG_OK);
                CHECK(状态 == AG_OK && 输出 != NULL);
                CHECK(strstr(输出, "IME桥测试") != NULL);
                有输入框 = 解析输入框坐标(输出, &输入X, &输入Y);
                free(输出);
                if (有输入框) {
                    snprintf(参数, sizeof(参数),
                             "{\"clear\":true,\"input_backend\":\"ime\","
                             "\"x\":%d,\"y\":%d}", 输入X, 输入Y);
                    CHECK(调用远端工具("device_type", 参数,
                                        &状态, &错误, &输出) == AG_OK);
                    if (状态 != AG_OK || !输出 ||
                        strstr(输出, "\"verified\":true") == NULL) {
                        fprintf(stderr, "IME test: clear not verified: %s\n",
                                输出 ? 输出 : "(null)");
                    }
                    free(输出);
                }
            }
        }
    }

    if ((!真实 || !*真实) && !访问模式) {
        CHECK(调用远端工具("device_tap", "{\"x\":12,\"y\":34}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        free(输出);
        CHECK(调用远端工具("device_tap_text", "{\"text\":\"设置\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\"x\":200") != NULL);
        free(输出);
        CHECK(调用远端工具("device_type", "{\"text\":\"hello\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        free(输出);
        /* 纯 adb 的 input text 不能打中文；fake adb 下 UiAutomation 助手
         * 执行失败，ADB 后端必须自己报出 helper_error，不能调用无障碍。 */
        CHECK(调用远端工具("device_type", "{\"text\":\"你好\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        if (!输出 ||
            strstr(输出, "\"input_backend\":\"none\"") == NULL ||
            strstr(输出, "\"helper_error\"") == NULL ||
            strstr(输出, "\"hint\"") == NULL) {
            fprintf(stderr, "unicode adb failure out=%s err=%s\n",
                    输出 ? 输出 : "(null)", 错误.消息);
        }
        CHECK(输出 != NULL);
        CHECK(strstr(输出, "\"input_backend\":\"none\"") != NULL);
        CHECK(strstr(输出, "\"helper_error\"") != NULL);
        CHECK(strstr(输出, "\"hint\"") != NULL);
        CHECK(strstr(输出, "\"input_backend\":\"accessibility\"") == NULL);
        free(输出);
        CHECK(调用远端工具(
                  "device_shell",
                  "{\"command\":\"sleep 5; echo ok\",\"background\":true}",
                  &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        if (!输出 || strstr(输出, "\"background\":true") == NULL ||
            strstr(输出, "\"pid\":4242") == NULL ||
            strstr(输出, "agent-shell-test.log") == NULL) {
            fprintf(stderr, "background shell out=%s err=%s\n",
                    输出 ? 输出 : "(null)", 错误.消息);
        }
        CHECK(输出 != NULL);
        CHECK(strstr(输出, "\"background\":true") != NULL);
        CHECK(strstr(输出, "\"pid\":4242") != NULL);
        CHECK(strstr(输出, "agent-shell-test.log") != NULL);
        free(输出);
        CHECK(调用远端工具("device_open", "{\"package\":\"com.example\"}",
                            &状态, &错误, &输出) == AG_OK);
        if (状态 != AG_OK || !输出) {
            fprintf(stderr, "device_open status=%d out=%s err=%s\n", 状态,
                    输出 ? 输出 : "(null)", 错误.消息);
        }
        CHECK(状态 == AG_OK && 输出 != NULL);
        free(输出);
        CHECK(调用远端工具("device_key", "{\"key\":\"select_all\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\"selection_verified\":false") != NULL);
        free(输出);
        /* 之前 device_open 需要看到全屏 frame；从这里开始模拟 ColorOS
         * 迷你窗，验证坐标手势结束后的自动展开。 */
        CHECK(写文本(浮窗标记, "1", 0));
        CHECK(调用远端工具("device_scroll", "{\"direction\":\"up\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        if (!输出 || !strstr(输出, "\"float_restored\":true")) {
            fprintf(stderr, "scroll float restore out=%s\n",
                    输出 ? 输出 : "(null)");
        }
        CHECK(输出 != NULL);
        CHECK(strstr(输出, "\"float_restored\":true") != NULL);
        free(输出);
        CHECK(调用远端工具(
                  "device_swipe",
                  "{\"x1\":540,\"y1\":1600,\"x2\":540,\"y2\":900}",
                  &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        if (!输出 || !strstr(输出, "\"float_restored\":true")) {
            fprintf(stderr, "swipe float restore out=%s\n",
                    输出 ? 输出 : "(null)");
        }
        CHECK(输出 != NULL);
        CHECK(strstr(输出, "\"float_restored\":true") != NULL);
        free(输出);
        /* 纯 adb 的 input swipe 只能两点直线，多段/停留必须明确拒绝，
         * 不能假装执行成功。 */
        CHECK(调用远端工具(
                  "device_swipe",
                  "{\"points\":[[100,2000],[100,500],[800,500]],"
                  "\"hold_ms\":600}", &状态, &错误, &输出) == AG_OK);
        if (!输出 || strstr(输出, "uiautomator helper") == NULL) {
            fprintf(stderr, "multi-point adb swipe status=%d out=%s\n",
                    状态, 输出 ? 输出 : "(null)");
        }
        CHECK(输出 != NULL);
        CHECK(strstr(输出, "uiautomator helper") != NULL);
        free(输出);
    }

    ag_buf 日志内容;
    初始化缓冲(&日志内容);
    if ((!真实 || !*真实) && !访问模式 &&
        文件读取(日志, &日志内容, 1024 * 1024, NULL) &&
        日志内容.长度 > 0) {
        CHECK(strstr(日志内容.数据, "input tap 12 34") != NULL);
        CHECK(strstr(日志内容.数据, "input tap 200 300") != NULL);
        CHECK(strstr(日志内容.数据, "input tap 150 940") != NULL);
        CHECK(strstr(日志内容.数据, "am start") != NULL);
        CHECK(strstr(日志内容.数据, "input keycombination 113 29") != NULL);
        if (助手大小 > 0) {
            /* fake adb 的 run-as/外部复制都返回 0 字节，迫使走内嵌
             * base64 兜底；断言它确实分块写入并解码。 */
            if (!strstr(日志内容.数据, "base64 -d") ||
                !strstr(日志内容.数据, "printf '%s'")) {
                fprintf(stderr, "embedded uiauto deployment missing: %s\n",
                        日志内容.数据);
            }
            CHECK(strstr(日志内容.数据, "base64 -d") != NULL);
            CHECK(strstr(日志内容.数据, "printf '%s'") != NULL);
        }
    }
    释放缓冲(&日志内容);

    if (访问模式) {
        CHECK(调用远端工具("device_tap_text", "{\"text\":\"设置\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        if (!strstr(输出, "\"x\":200")) {
            fprintf(stderr, "tap_text out=%s\n",
                    输出 ? 输出 : "(null)");
        }
        CHECK(strstr(输出, "\"x\":200") != NULL);
        free(输出);
        CHECK(调用远端工具("device_type", "{\"text\":\"你好\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\"unicode\":true") != NULL);
        free(输出);
        CHECK(调用远端工具("device_key", "{\"key\":\"home\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\"key\":3") != NULL);
        free(输出);
        CHECK(调用远端工具("device_open", "{\"package\":\"com.example\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        free(输出);
        CHECK(调用远端工具(
                  "device_swipe",
                  "{\"points\":[[100,2000],[100,500],[800,500]],"
                  "\"hold_ms\":600,\"duration_ms\":450}",
                  &状态, &错误, &输出) == AG_OK);
        if (状态 != AG_OK || !输出 ||
            strstr(输出, "\"points_count\":3") == NULL ||
            strstr(输出, "\"hold_ms\":600") == NULL ||
            strstr(输出, "\"duration_ms\":450") == NULL) {
            fprintf(stderr, "multi-point swipe status=%d out=%s\n",
                    状态, 输出 ? 输出 : "(null)");
        }
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "\"points_count\":3") != NULL);
        CHECK(strstr(输出, "\"hold_ms\":600") != NULL);
        CHECK(strstr(输出, "\"duration_ms\":450") != NULL);
        free(输出);
        CHECK(调用远端工具("device_shell", "{\"command\":\"echo hi\"}",
                            &状态, &错误, &输出) == AG_OK);
        CHECK(状态 == AG_OK && 输出 != NULL);
        CHECK(strstr(输出, "requires adb or root") != NULL);
        free(输出);
    }

    关闭进程插件管理器();
    /* 宿主正在把配置分配切到内核内存池；测试进程的 free 与分配器
     * 暂不匹配，进程退出时交给内核回收，避免误报堆损坏。 */
    fprintf(stderr, "device test ok (workspace %s)\n", 工作区);
    return 0;
}

int main(void)
{
    return 测试运行协程(测试主体, NULL) == 0 ? 0 : 1;
}
