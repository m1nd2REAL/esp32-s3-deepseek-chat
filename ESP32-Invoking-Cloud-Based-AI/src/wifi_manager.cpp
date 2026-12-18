#include "wifi_manager.h"

#include <WiFi.h>
#include "app_config.h"
#include "secrets.h"

void printWiFiStatus()
{
    if (WiFi.isConnected())
    {
        Serial.printf("[WiFi] IP %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(),
                      static_cast<int>(WiFi.RSSI()));
    }
    else
    {
        Serial.printf("[WiFi] 未连接，状态码 %d\n", static_cast<int>(WiFi.status()));
    }
}

bool connectWiFi()
{
    if (WiFi.isConnected())
    {
        return true;
    }
    if (!WiFi.mode(WIFI_STA))
    {
        Serial.println("[WiFi] STA 模式启动失败");
        return false;
    }
    if (!WiFi.setSleep(false))
    {
        Serial.println("[WiFi] 关闭省电模式失败");
    }

    for (int iAttempt = 1; iAttempt <= appConfig::iWifiAttempts; ++iAttempt)
    {
        Serial.printf("[WiFi] 正在连接 (%d/%d)\n", iAttempt, appConfig::iWifiAttempts);
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
        const uint32_t u32StartedAt = millis();
        while (millis() - u32StartedAt < appConfig::u32WifiTimeoutMs)
        {
            if (WiFi.isConnected())
            {
                printWiFiStatus();
                return true;
            }
            delay(250);
        }
        printWiFiStatus();
        WiFi.disconnect();
        delay(300);
    }
    Serial.println("[WiFi] 连接超时，下次提问时重试");
    return false;
}
