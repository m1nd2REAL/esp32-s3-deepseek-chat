#pragma once

#include <Arduino.h>

// 调试模式跳过证书校验。部署前填入 PEM 根证书并切换为 0。
#ifndef USE_INSECURE_TLS
#define USE_INSECURE_TLS 1
#endif
#if !USE_INSECURE_TLS
constexpr char DEEPSEEK_ROOT_CA[] = "";
#endif

namespace appConfig
{
    constexpr char cEndpoint[] = "https://api.deepseek.com/chat/completions";
    constexpr char cModel[] = "deepseek-chat";
    constexpr bool bStream = false;
    constexpr uint32_t u32MaxTokens = 256;
    constexpr float fTemperature = 0.7f;
    constexpr int32_t i32ConnectTimeoutMs = 10000;
    constexpr uint16_t u16ReadTimeoutMs = 60000;
    constexpr size_t szMaxPayloadBytes = 32 * 1024;
    constexpr size_t szMaxResponseBytes = 64 * 1024;
    constexpr uint32_t u32WifiTimeoutMs = 15000;
    constexpr int iWifiAttempts = 2;

    constexpr uint32_t u32BaudRate = 115200;
    constexpr size_t szMaxQuestionBytes = 2048;
    constexpr size_t szRxBufferBytes = 4096;
    constexpr BaseType_t networkCore = 1;
    constexpr uint32_t u32NetworkStackBytes = 16384;
    constexpr UBaseType_t queueDepth = 3;
}
