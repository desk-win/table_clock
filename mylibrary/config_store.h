#ifndef __CONFIG_STORE_H
#define __CONFIG_STORE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 各字段最大长度（不含结尾 '\0'） */
#define CONFIG_STORE_SSID_MAX  32
#define CONFIG_STORE_PASS_MAX  63
#define CONFIG_STORE_TZ_MAX    31

/* WiFi 账号密码是否已保存 */
bool config_store_has_wifi(void);

/* 读取已保存的 WiFi 账号密码。返回 false 表示从未保存过。 */
bool config_store_get_wifi(char *ssid, size_t ssid_len, char *pass, size_t pass_len);

/* 保存 WiFi 账号密码（超长自动截断）。返回是否成功。 */
bool config_store_set_wifi(const char *ssid, const char *pass);

/* 读取时区（POSIX TZ 串，如 "CST-8"）。未保存时写入默认 "CST-8" 并返回该默认值。 */
bool config_store_get_tz(char *tz, size_t tz_len);

/* 保存时区（POSIX TZ 串）。返回是否成功。 */
bool config_store_set_tz(const char *tz);

#ifdef __cplusplus
}
#endif

#endif /* __CONFIG_STORE_H */
