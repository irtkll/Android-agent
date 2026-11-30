#include "adb_key.h"
#include "adb_pairing.h"
#include "test_common.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int main(void)
{
    char *根 = 创建测试临时目录();
    CHECK(根);
    char 目录[512];
    snprintf(目录, sizeof(目录), "%s/adb-state", 根);
    CHECK(mkdir(目录, 0700) == 0);
    char 密钥路径[640];
    snprintf(密钥路径, sizeof(密钥路径), "%s/adbkey.der", 目录);

    ag_error 错误;
    清空错误(&错误);

    adb无线配置 缺失;
    CHECK(adb读取无线配置(密钥路径, &缺失, &错误) == AG_OK);
    CHECK(!缺失.已配置);

    adb无线配置 写入;
    memset(&写入, 0, sizeof(写入));
    写入.已配置 = true;
    复制字符串(写入.授权, "wireless", sizeof(写入.授权));
    复制字符串(写入.主机, "127.0.0.1", sizeof(写入.主机));
    写入.端口 = 45678;
    复制字符串(写入.设备GUID, "adb-TEST-GUID", sizeof(写入.设备GUID));
    CHECK(adb写入无线配置(密钥路径, &写入, &错误) == AG_OK);

    adb无线配置 读出;
    CHECK(adb读取无线配置(密钥路径, &读出, &错误) == AG_OK);
    CHECK(读出.已配置);
    CHECK_STR_EQ(读出.授权, "wireless");
    CHECK_STR_EQ(读出.主机, "127.0.0.1");
    CHECK(读出.端口 == 45678);
    CHECK_STR_EQ(读出.设备GUID, "adb-TEST-GUID");

    adb密钥 密钥;
    CHECK(adb密钥初始化(&密钥, &错误) == AG_OK);
    CHECK(adb密钥加载或生成(&密钥, 密钥路径, &错误) == AG_OK);
    char 公钥[2048];
    CHECK(adb公钥文本(&密钥, 公钥, sizeof(公钥), &错误) == AG_OK);
    CHECK(strlen(公钥) > 600);
    CHECK(strstr(公钥, " androidagent@android") != NULL);
    adb密钥销毁(&密钥);

    char 状态文件[640];
    snprintf(状态文件, sizeof(状态文件), "%s/adb_wireless.json", 目录);
    remove(状态文件);
    CHECK(adb读取无线配置(密钥路径, &缺失, &错误) == AG_OK);
    CHECK(!缺失.已配置);
    remove(密钥路径);
    递归删除测试目录(根);
    free(根);
    printf("adb wireless state and key tests passed\n");
    return 0;
}
