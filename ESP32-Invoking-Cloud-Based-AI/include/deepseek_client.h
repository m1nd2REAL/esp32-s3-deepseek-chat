#pragma once

#include "app_config.h"
#include "psram_json_allocator.h"

struct ChatMessage
{
    const char *pRole;
    const char *pContent;
};

// 消息由调用方持有，按时间顺序排列，可在首项传入 system 消息。
struct ChatRequest
{
    const ChatMessage *pMessages;
    size_t szMessageCount;
    const char *pModel = appConfig::cModel;
    uint32_t u32MaxTokens = appConfig::u32MaxTokens;
    float fTemperature = appConfig::fTemperature;
};

struct HttpResponse
{
    int iHttpCode = 0;
    PsramBuffer body
    {
        appConfig::szMaxResponseBytes
    };
};

struct ChatReply
{
    const char *pContent;
};

// 文本仅在回调期间有效，异步显示或语音任务应复制后再入队。
using ReplyHandler = void (*)(const ChatReply *pReply);

bool buildPayload(const ChatRequest *pRequest, PsramBuffer *pPayload);
bool callDeepSeek(PsramBuffer *pPayload, HttpResponse *pResponse);
bool extractReply(const HttpResponse *pResponse, ReplyHandler onReply);
