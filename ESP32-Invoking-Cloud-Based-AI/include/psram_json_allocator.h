#pragma once

#include <algorithm>
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp32-hal-psram.h>

class PsramJsonAllocator final : public ArduinoJson::Allocator
{
public:
    void *allocate(size_t szSize) override
    {
        return psramFound() ? ps_malloc(szSize) : malloc(szSize);
    }

    void deallocate(void *pPtr) override
    {
        free(pPtr);
    }

    void *reallocate(void *pPtr, size_t szSize) override
    {
        return psramFound() ? ps_realloc(pPtr, szSize) : realloc(pPtr, szSize);
    }
};

// 同时作为 ArduinoJson 输出和 HTTPClient 解分块后的写入目标。
class PsramBuffer final : public Stream
{
public:
    explicit PsramBuffer(size_t szLimit) : szLimit_(szLimit)
    {
    }

    PsramBuffer(const PsramBuffer &) = delete;
    PsramBuffer &operator=(const PsramBuffer &) = delete;

    ~PsramBuffer() override
    {
        allocator_.deallocate(pData_);
    }

    bool bReserve(size_t szSize)
    {
        if (szSize > szLimit_)
        {
            return false;
        }
        if (szSize <= szCapacity_)
        {
            return true;
        }
        auto *pNext = static_cast<char *>(allocator_.reallocate(pData_, szSize + 1));
        if (!pNext)
        {
            return false;
        }
        pData_ = pNext;
        szCapacity_ = szSize;
        pData_[szLength_] = '\0';
        return true;
    }

    size_t write(const uint8_t *pBytes, size_t szCount) override
    {
        if (!szCount || szCount > szLimit_ - szLength_)
        {
            return 0;
        }
        const size_t szRequired = szLength_ + szCount;
        if (szRequired > szCapacity_)
        {
            const size_t szGrowth = szCapacity_ ? szCapacity_ * 2 : 1024;
            if (!bReserve(std::min(szLimit_, std::max(szRequired, szGrowth))))
            {
                return 0;
            }
        }
        memcpy(pData_ + szLength_, pBytes, szCount);
        szLength_ = szRequired;
        pData_[szLength_] = '\0';
        return szCount;
    }

    size_t write(uint8_t u8Byte) override
    {
        return write(&u8Byte, 1);
    }

    int available() override
    {
        return 0;
    }

    int read() override
    {
        return -1;
    }

    int peek() override
    {
        return -1;
    }

    uint8_t *pBytes()
    {
        return reinterpret_cast<uint8_t *>(pData_);
    }

    const char *pData() const
    {
        return pData_;
    }

    size_t szSize() const
    {
        return szLength_;
    }

private:
    PsramJsonAllocator allocator_;
    const size_t szLimit_;
    char *pData_ = nullptr;
    size_t szLength_ = 0;
    size_t szCapacity_ = 0;
};
