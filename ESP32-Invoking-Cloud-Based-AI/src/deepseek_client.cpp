#include "deepseek_client.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "secrets.h"

namespace
{
    // Core 3.3.9 的 writeToStream 在连接未断开且没有数据时可能持续轮询。
    class DeepSeekConnection final : public WiFiClientSecure
    {
    public:
        void startBodyRead()
        {
            u32LastDataMs_ = millis();
            bReading_ = true;
            bTimedOut_ = false;
        }

        int available() override
        {
            const int iBytes = WiFiClientSecure::available();
            if (!bReading_)
            {
                return iBytes;
            }
            if (iBytes > 0)
            {
                u32LastDataMs_ = millis();
            }
            else if (millis() - u32LastDataMs_ >= appConfig::u16ReadTimeoutMs)
            {
                bTimedOut_ = true;
                stop();
            }
            else
            {
                delay(1);
            }
            return iBytes;
        }

        void stop() override
        {
            bReading_ = false;
            WiFiClientSecure::stop();
        }

        bool bTimedOut() const
        {
            return bTimedOut_;
        }

    private:
        uint32_t u32LastDataMs_ = 0;
        bool bReading_ = false;
        bool bTimedOut_ = false;
    };
}

bool buildPayload(const ChatRequest *pRequest, PsramBuffer *pPayload)
{
    if (!pRequest || !pRequest->pMessages || !pRequest->szMessageCount || !pRequest->pModel ||
        !pPayload || pPayload->szSize())
    {
        return false;
    }

    PsramJsonAllocator allocator;
    JsonDocument doc(&allocator);
    doc["model"] = pRequest->pModel;
    doc["stream"] = appConfig::bStream;
    doc["max_tokens"] = pRequest->u32MaxTokens;
    doc["temperature"] = pRequest->fTemperature;
    JsonArray messages = doc["messages"].to<JsonArray>();
    for (size_t szIndex = 0; szIndex < pRequest->szMessageCount; ++szIndex)
    {
        const ChatMessage *pMessage = &pRequest->pMessages[szIndex];
        if (!pMessage->pRole || !pMessage->pContent)
        {
            return false;
        }
        JsonObject item = messages.add<JsonObject>();
        item["role"] = pMessage->pRole;
        item["content"] = pMessage->pContent;
    }
    if (doc.overflowed())
    {
        return false;
    }
    const size_t szLength = measureJson(doc);
    return pPayload->bReserve(szLength) && serializeJson(doc, *pPayload) == szLength;
}

bool callDeepSeek(PsramBuffer *pPayload, HttpResponse *pResponse)
{
    // 仅网络任务访问该实例。关闭 keep-alive，使 end() 实际释放 TLS 缓冲。
    static DeepSeekConnection client;
    HTTPClient http;
    String apiKey = DEEPSEEK_API_KEY;
    apiKey.trim();
    String authHeader = String("Bearer ") + apiKey;

    if (!pPayload || !pPayload->szSize() || !pResponse || pResponse->body.szSize() ||
        apiKey.isEmpty() || authHeader.length() != apiKey.length() + strlen("Bearer "))
    {
        http.end();
        Serial.println("[HTTPS] 请求参数无效或鉴权头分配失败");
        return false;
    }
#if USE_INSECURE_TLS
    client.setInsecure();
#else
    if (!DEEPSEEK_ROOT_CA[0])
    {
        http.end();
        Serial.println("[TLS] 请先配置 DEEPSEEK_ROOT_CA");
        return false;
    }
    client.setCACert(DEEPSEEK_ROOT_CA);
#endif
    client.setHandshakeTimeout(appConfig::i32ConnectTimeoutMs / 1000);
    if (!http.begin(client, appConfig::cEndpoint))
    {
        http.end();
        Serial.println("[HTTPS] 初始化失败");
        return false;
    }
    http.setReuse(false);
    http.setConnectTimeout(appConfig::i32ConnectTimeoutMs);
    http.setTimeout(appConfig::u16ReadTimeoutMs);
    http.addHeader("Authorization", authHeader);
    http.addHeader("Content-Type", "application/json");

    const int iHttpCode = http.POST(pPayload->pBytes(), pPayload->szSize());
    pResponse->iHttpCode = iHttpCode;
    if (iHttpCode != HTTP_CODE_OK)
    {
        http.end();
        if (iHttpCode < 0)
        {
            Serial.printf("[HTTPS] %d %s\n", iHttpCode, HTTPClient::errorToString(iHttpCode).c_str());
        }
        else
        {
            Serial.printf("[DeepSeek] HTTP %d\n", iHttpCode);
            switch (iHttpCode)
            {
                case 400:
                case 422:
                    Serial.println("请检查模型和请求参数");
                    break;
                case 401:
                    Serial.println("请检查 include/secrets.h 中的 API Key");
                    break;
                case 402:
                    Serial.println("请检查账户余额");
                    break;
                case 429:
                    Serial.println("请求过于频繁，请稍后重试");
                    break;
                default:
                    break;
            }
        }
        return false;
    }

    const int iLength = http.getSize();
    if (iLength > 0 && !pResponse->body.bReserve(static_cast<size_t>(iLength)))
    {
        http.end();
        Serial.println("[HTTPS] 响应超过上限或内存不足");
        return false;
    }
    // writeToStream 同时处理 Content-Length 和 chunked 响应。
    client.startBodyRead();
    const int iReceived = http.writeToStream(&pResponse->body);
    http.end();
    if (client.bTimedOut())
    {
        Serial.println("[HTTPS] 响应读取超时");
        return false;
    }
    if (iReceived <= 0 || static_cast<size_t>(iReceived) != pResponse->body.szSize() ||
        (iLength >= 0 && iReceived != iLength))
    {
        Serial.printf("[HTTPS] 响应为空、超限或读取不完整 (%d)\n", iReceived);
        return false;
    }
    return true;
}

bool extractReply(const HttpResponse *pResponse, ReplyHandler onReply)
{
    if (!pResponse || pResponse->iHttpCode != HTTP_CODE_OK || !pResponse->body.szSize() ||
        !onReply)
    {
        return false;
    }

    PsramJsonAllocator allocator;
    JsonDocument res(&allocator);
    const DeserializationError error = deserializeJson(res, pResponse->body.pData(), pResponse->body.szSize());
    if (error)
    {
        Serial.printf("[JSON] 解析失败 %s\n", error.c_str());
        return false;
    }
    const char *pErrorMessage = res["error"]["message"].as<const char *>();
    if (pErrorMessage && *pErrorMessage)
    {
        Serial.printf("[DeepSeek] %.200s\n", pErrorMessage);
        return false;
    }
    const char *pContent = res["choices"][0]["message"]["content"].as<const char *>();
    if (!pContent || !*pContent)
    {
        Serial.println("[DeepSeek] 回复内容为空或缺少 choices[0].message.content");
        return false;
    }
    const ChatReply reply
    {
        pContent
    };
    onReply(&reply);
    return true;
}
