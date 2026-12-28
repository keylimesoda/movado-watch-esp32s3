#include "watch_ntp.h"
#include "watch_board.h"

#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "watch_ntp";
static EventGroupHandle_t s_ev;
#define BIT_GOT_IP  (1 << 0)
#define BIT_FAIL    (1 << 1)

static bool s_netif_inited = false;
static esp_netif_t *s_sta_netif = NULL;

static void wifi_evt_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_ev) xEventGroupSetBits(s_ev, BIT_FAIL);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        if (s_ev) xEventGroupSetBits(s_ev, BIT_GOT_IP);
    }
}

static bool load_wifi_creds(char *ssid, size_t ssid_sz, char *pass, size_t pass_sz) {
    nvs_handle_t h;
    if (nvs_open("gpuck", NVS_READONLY, &h) != ESP_OK) return false;
    size_t sl = ssid_sz, pl = pass_sz;
    bool ok = (nvs_get_str(h, "wifi_ssid", ssid, &sl) == ESP_OK && ssid[0] != '\0');
    if (nvs_get_str(h, "wifi_pass", pass, &pl) != ESP_OK) pass[0] = '\0';
    nvs_close(h);
    return ok;
}

bool watch_ntp_sync_once(int timeout_ms) {
    char ssid[64] = {0}, pass[64] = {0};
    if (!load_wifi_creds(ssid, sizeof(ssid), pass, sizeof(pass))) {
        ESP_LOGW(TAG, "No Wi-Fi credentials found in NVS 'gpuck'");
        return false;
    }

    ESP_LOGI(TAG, "Starting one-shot Wi-Fi NTP sync on '%s'...", ssid);

    if (!s_netif_inited) {
        esp_netif_init();
        esp_err_t e = esp_event_loop_create_default();
        (void)e;
        s_sta_netif = esp_netif_create_default_wifi_sta();
        s_netif_inited = true;
    }

    s_ev = xEventGroupCreate();
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&wcfg) != ESP_OK) {
        vEventGroupDelete(s_ev); s_ev = NULL;
        return false;
    }

    esp_event_handler_instance_t h_wifi = NULL, h_ip = NULL;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_evt_handler, NULL, &h_wifi);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_evt_handler, NULL, &h_ip);

    wifi_config_t cfg = {0};
    snprintf((char *)cfg.sta.ssid, sizeof(cfg.sta.ssid), "%.*s", (int)(sizeof(cfg.sta.ssid) - 1), ssid);
    snprintf((char *)cfg.sta.password, sizeof(cfg.sta.password), "%.*s", (int)(sizeof(cfg.sta.password) - 1), pass);
    cfg.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    esp_wifi_start();

    bool synced = false;
    EventBits_t bits = xEventGroupWaitBits(s_ev, BIT_GOT_IP | BIT_FAIL, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms > 2000 ? timeout_ms - 1500 : 3500));
    if (bits & BIT_GOT_IP) {
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "time.google.com");
        esp_sntp_setservername(1, "pool.ntp.org");
        esp_sntp_init();

        int wait_steps = 40; // up to 4.0s for NTP reply
        while (wait_steps-- > 0) {
            time_t now = 0;
            time(&now);
            if (now > 1735689600LL) { // >= 2025-01-01
                synced = true;
                watch_board_rtc_write_utc(now);
                nvs_handle_t nh;
                if (nvs_open("mwatch", NVS_READWRITE, &nh) == ESP_OK) {
                    nvs_set_i64(nh, "last_utc", (int64_t)now);
                    nvs_commit(nh);
                    nvs_close(nh);
                }
                ESP_LOGI(TAG, "NTP synced! UTC=%lld (RTC=%s)",
                         (long long)now, watch_board_has_rtc() ? "updated" : "n/a");
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        esp_sntp_stop();
    } else {
        ESP_LOGW(TAG, "Wi-Fi connect timed out / failed");
    }

    // Power Wi-Fi 100% OFF so radio draws 0 mA in watch operation!
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, h_wifi);
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, h_ip);
    esp_wifi_disconnect();
    esp_wifi_stop();
    esp_wifi_deinit();
    vEventGroupDelete(s_ev);
    s_ev = NULL;
    return synced;
}
