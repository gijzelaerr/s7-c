#include <s7/client.h>
#include <s7/version.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    s7_client *client = s7_client_new();
    s7_client_free(client);
    printf("s7 %s\n", s7_version());
    return strcmp(s7_version(), S7_VERSION_STRING) != 0;
}
