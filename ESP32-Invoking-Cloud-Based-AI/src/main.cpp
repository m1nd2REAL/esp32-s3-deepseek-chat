#include <Arduino.h>
#include "app_config.h"
#include "deepseek_client.h"
#include "secrets.h"
#include "wifi_manager.h"

namespace
{
    // 队列按值复制整条提问，串口可立即复用输入缓冲。
    struct Question
    {
        char cText[appConfig::szMaxQuestionBytes + 1];
    };

    struct SerialInput
    {
        Question question;
        size_t szLength;
        bool bOverflow;
    };

    struct MemorySnapshot
    {
        uint32_t u32FreeHeap;
        uint32_t u32MinFreeHeap;
        uint32_t u32FreePsram;
    };

    QueueHandle_t questionQueue = nullptr;

    void printMemory(const char *pStage)
    {
        const MemorySnapshot snapshot
        {
            ESP.getFreeHeap(),
            ESP.getMinFreeHeap(),
            ESP.getFreePsram()
        };
        Serial.printf("[%s] SRAM 剩余 %lu B，历史最低 %lu B，PSRAM 剩余 %lu B\n",
                      pStage, static_cast<unsigned long>(snapshot.u32FreeHeap),
                      static_cast<unsigned long>(snapshot.u32MinFreeHeap),
                      static_cast<unsigned long>(snapshot.u32FreePsram));
    }

    bool bCredentialsReady()
    {
        const String ssid = WIFI_SSID;
        const String password = WIFI_PASSWORD;
        String apiKey = DEEPSEEK_API_KEY;
        apiKey.trim();
        return !ssid.isEmpty() && ssid != "YOUR_WIFI_SSID" &&
               !password.isEmpty() && password != "YOUR_WIFI_PASSWORD" &&
               !apiKey.isEmpty() && apiKey != "sk-your-deepseek-api-key";
    }

    void printReply(const ChatReply *pReply)
    {
        Serial.printf("\n[DeepSeek]\n%s\n\n", pReply->pContent);
    }

    void processQuestion(const Question *pQuestion)
    {
        if (!connectWiFi())
        {
            return;
        }
        const ChatMessage messages[] =
        {
            {
                "user",
                pQuestion->cText
            }
        };
        const ChatRequest request
        {
            messages,
            1
        };
        HttpResponse response;
        {
            PsramBuffer payload(appConfig::szMaxPayloadBytes);
            if (!buildPayload(&request, &payload))
            {
                Serial.println("[JSON] 构造请求失败，请检查消息长度和剩余内存");
                return;
            }
            if (!callDeepSeek(&payload, &response))
            {
                return;
            }
        }
        // 此时 TLS 和请求体均已释放。
        extractReply(&response, printReply);
    }

    void networkTask(void *)
    {
        Question question;
        for (;;)
        {
            if (xQueueReceive(questionQueue, &question, portMAX_DELAY) == pdTRUE)
            {
                printMemory("请求前");
                processQuestion(&question);
                printMemory("请求后");
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    void submitLine(SerialInput *pInput)
    {
        if (pInput->bOverflow)
        {
            Serial.printf("[串口] 超过 %u 字节，已丢弃整行\n",
                          static_cast<unsigned>(appConfig::szMaxQuestionBytes));
            return;
        }
        char *pText = pInput->question.cText;
        pText[pInput->szLength] = '\0';
        if (strspn(pText, " \t") == pInput->szLength)
        {
            return;
        }
        if (strcmp(pText, "/mem") == 0)
        {
            printMemory("当前");
        }
        else if (strcmp(pText, "/wifi") == 0)
        {
            printWiFiStatus();
        }
        else if (!questionQueue)
        {
            Serial.println("[串口] 网络任务未启动，请检查启动提示");
        }
        else if (xQueueSend(questionQueue, &pInput->question, 0) != pdTRUE)
        {
            Serial.println("[串口] 队列已满，请稍后重新发送");
        }
    }

    void readSerialByte(SerialInput *pInput, char cIncoming)
    {
        if (cIncoming == '\r' || cIncoming == '\n')
        {
            submitLine(pInput);
            pInput->szLength = 0;
            pInput->bOverflow = false;
        }
        else if (!pInput->bOverflow && cIncoming != '\0')
        {
            if (cIncoming == '\b' || cIncoming == 0x7f)
            {
                // 退格时连同 UTF-8 续字节一起移除。
                while (pInput->szLength && (pInput->question.cText[--pInput->szLength] & 0xc0) == 0x80)
                {
                }
            }
            else if (pInput->szLength < appConfig::szMaxQuestionBytes)
            {
                pInput->question.cText[pInput->szLength++] = cIncoming;
            }
            else
            {
                pInput->bOverflow = true;
            }
        }
    }
}

void setup()
{
    Serial.setRxBufferSize(appConfig::szRxBufferBytes);
    Serial.begin(appConfig::u32BaudRate);
    Serial.printf("\n[启动] UART0，PSRAM %s，总量 %lu B\n",
                  psramFound() ? "已启用" : "不可用，回退到内部堆",
                  static_cast<unsigned long>(ESP.getPsramSize()));
    printMemory("启动");
    Serial.println("输入 /mem 查看内存，/wifi 查看网络状态");
    if (!bCredentialsReady())
    {
        Serial.println("[配置] 请在 include/secrets.h 填写 WIFI_SSID、WIFI_PASSWORD 和 DEEPSEEK_API_KEY，重新编译并烧录");
        return;
    }
#if USE_INSECURE_TLS
    Serial.println("[TLS] 调试模式未校验服务器证书");
#endif
    connectWiFi();
    questionQueue = xQueueCreate(appConfig::queueDepth, sizeof(Question));
    if (!questionQueue)
    {
        Serial.println("[启动] 提问队列创建失败，内存不足");
        return;
    }
    if (xTaskCreatePinnedToCore(networkTask, "deepseek", appConfig::u32NetworkStackBytes,
                                nullptr, 1, nullptr, appConfig::networkCore) != pdPASS)
    {
        vQueueDelete(questionQueue);
        questionQueue = nullptr;
        Serial.println("[启动] 网络任务创建失败");
        return;
    }
    Serial.println("请输入问题，回车发送");
}

void loop()
{
    static SerialInput input;
    int iPending = Serial.available();
    while (iPending-- > 0)
    {
        const int iIncoming = Serial.read();
        if (iIncoming < 0)
        {
            break;
        }
        readSerialByte(&input, static_cast<char>(iIncoming));
    }
    vTaskDelay(pdMS_TO_TICKS(10));
}
