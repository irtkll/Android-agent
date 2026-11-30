#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static long 取标识(const char *行)
{
    const char *标识 = strstr(行, "\"id\":");
    if (!标识) {
        return 0;
    }
    return strtol(标识 + 5, NULL, 10);
}

int main(void)
{
    char 行[65536];
    while (fgets(行, sizeof(行), stdin)) {
        long 标识 = 取标识(行);
        if (strstr(行, "\"method\":\"initialize\"")) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":"
                   "{\"protocolVersion\":\"2024-11-05\","
                   "\"capabilities\":{},\"serverInfo\":"
                   "{\"name\":\"fake\",\"version\":\"1.0\"}}}\n",
                   标识);
        } else if (strstr(行, "\"method\":\"tools/list\"")) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":"
                   "{\"tools\":[{\"name\":\"echo\","
                   "\"description\":\"Echo from fake server\","
                   "\"inputSchema\":{\"type\":\"object\","
                   "\"properties\":{\"value\":{\"type\":\"string\"}}}}]}}\n",
                   标识);
        } else if (strstr(行, "\"method\":\"tools/call\"")) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":"
                   "{\"content\":[{\"type\":\"text\","
                   "\"text\":\"pid:%d\"}],\"isError\":false}}\n",
                   标识, (int)getpid());
        }
        fflush(stdout);
    }
    return 0;
}
