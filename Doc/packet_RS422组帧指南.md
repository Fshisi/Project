# XC-TQP1A 多参数传感器 · packet 组帧指南

把同一次采样的五个值放进 `Packet_Data`，调用一次 `PACKET_Build()`，得到可直接发送的 22 字节。采集层负责提供有效数据，`packet.c` 只做范围检查、编码和校验，主循环负责定时、发送和更新计数。这样可以先在电脑上验证每个字节，再接传感器。

本文针对 [RS-422 通讯协议](../../../../多参数气体传感器+RS422A通讯协议A版-外发+WF20260924.pdf) 的周期上报帧。文件名写 A 版，封面和更改目录标为 **B 版**（RJ-XC-TQP1A-WF，2026-09-23）。以下采用 PDF 第 5～6 页的表 1 和第 1.2 节。与旧设计相比，只实现这一种固定帧，去掉模板选择和任意下标写入。

## 1. 先确定线上字节

**921600 bps，8N1，每 50 ms 一帧，固定 22 字节，多字节字段高字节先发。** 表内字节编号从 0 开始。下表最后一列是第 5 节测试数据的发送顺序。

| 字节 | 字段 | 输入范围与编码 | 示例 HEX |
|---|---|---|---|
| 0～1 | 同步字 | 固定 | AA 55 |
| 2 | 长度 | 22，含校验 | 16 |
| 3～4 | 命令、状态 | 各 1 字节 | C0 FF |
| 5～6 | 软件版本 | V1.01 暂按 0x0065 大端发送 | 00 65 |
| 7～8 | 备用 | 固定 | FF FF |
| 9～10 | 氧气 | 1.0～95.0%，传入百分数的 10 倍 | 00 D1 |
| 11～12 | CO₂ | 400～60000 ppm，直接写入 | 01 A4 |
| 13～14 | 绝对气压 | 30000～150000 Pa，除以 4 | 62 F3 |
| 15～16 | 表面气压 | −3000～3000 Pa，先加 3000 再除以 5 | 02 70 |
| 17～18 | 温度 | −55.0～70.0 ℃，传入摄氏度的 10 倍，再加 600 | 03 43 |
| 19～20 | 循环计数 | 1～65535，下一帧回到 1 | 00 01 |
| 21 | 校验和 | 暂取字节 0～20 的累加和低八位 | BB |

### 联调前核对两处协议歧义

- **版本**。表 1 的内容列给出 `65 00`，备注写的是 `0065H`。按正文大端规则，后者应发 `00 65`。本文采用后者。若上位机实测要求 `65 00`，仅将代码中的 `PACKET_VERSION_WORD` 改成 `0x6500U`。交换字节不改变累加和，因此要单独核对这两个字节。
- **校验**。原文写累加至字节 21，但 21 本身就是校验值。本文等价于先将 21 清零再累加全帧。请用上位机已认可的报文验证；如果要求含校验的总和低八位为 0，则应改成 `(uint8_t)(0U - sum)`，示例末字节会变为 `45`。

## 2. User/App/packet.h

用以下内容替换当前头文件的占位代码。输入统一用有符号 32 位整数，便于检查负值和超范围值，避免 101325 Pa 在进入函数前被截断。结构体只在程序内部使用，不能直接把内存布局发到串口。

```c
#ifndef PACKET_H
#define PACKET_H

#include <stdint.h>
#include <stddef.h>

#define PACKET_SIZE 22U

typedef struct
{
    int32_t o2_x10;       /* 209 表示 20.9% */
    int32_t co2_ppm;      /* 420 表示 420 ppm */
    int32_t abs_pa;       /* 绝对气压，Pa */
    int32_t surface_pa;   /* 表面气压，Pa，可为负 */
    int32_t temp_x10;     /* -125 表示 -12.5 ℃ */
} Packet_Data;

/* 成功返回 22，失败返回 0，失败时不修改 out。 */
uint8_t PACKET_Build(const Packet_Data *data, uint16_t count,
                     uint8_t *out, size_t capacity);

#endif
```

## 3. User/App/packet.c

用以下实现替换当前模板描述符。协议未指定超量程处理与舍入方式。这里选择超量程时整帧拒发，避免把故障值伪装成正常量程边界。气压在偏置后采用整数除法向下取整，绝压误差小于 4 Pa，表压误差小于 5 Pa。

```c
#include "packet.h"

#define PACKET_VERSION_WORD 0x0065U

static void put_be16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)(value & 0xFFU);
}

uint8_t PACKET_Build(const Packet_Data *data, uint16_t count,
                     uint8_t *out, size_t capacity)
{
    uint8_t i;
    uint16_t sum = 0U;

    if ((data == NULL) || (out == NULL) ||
        (capacity < PACKET_SIZE) || (count == 0U))
    {
        return 0U;
    }

    if ((data->o2_x10 < 10)      || (data->o2_x10 > 950) ||
        (data->co2_ppm < 400)    || (data->co2_ppm > 60000) ||
        (data->abs_pa < 30000)   || (data->abs_pa > 150000) ||
        (data->surface_pa < -3000) || (data->surface_pa > 3000) ||
        (data->temp_x10 < -550)  || (data->temp_x10 > 700))
    {
        return 0U;
    }

    out[0] = 0xAAU;
    out[1] = 0x55U;
    out[2] = PACKET_SIZE;
    out[3] = 0xC0U;
    out[4] = 0xFFU;
    put_be16(&out[5], PACKET_VERSION_WORD);
    out[7] = 0xFFU;
    out[8] = 0xFFU;

    put_be16(&out[9],  (uint16_t)data->o2_x10);
    put_be16(&out[11], (uint16_t)data->co2_ppm);
    put_be16(&out[13], (uint16_t)(data->abs_pa / 4));
    put_be16(&out[15], (uint16_t)((data->surface_pa + 3000) / 5));
    put_be16(&out[17], (uint16_t)(data->temp_x10 + 600));
    put_be16(&out[19], count);

    for (i = 0U; i < PACKET_SIZE - 1U; ++i)
    {
        sum += out[i];
    }
    out[21] = (uint8_t)(sum & 0xFFU);
    return PACKET_SIZE;
}
```

## 4. 接到当前 Keil 工程

1. 将 `User/App/packet.c` 加入 `Project/Code_Template.uvprojx` 的应用源文件分组。工程已包含 `User/App` 头文件路径。
2. 确认板上 RS-422 收发器连接 USART1（当前驱动 TX 为 PA9，RX 为 PA10）。如果实际接其他串口，请同时替换初始化函数和发送句柄。若有发送使能脚，按板上电路配置。
3. 将 `User/Drivers/uart.h` 和 `uart.c` 两处的 `UART1_Init(uint16_t baudrate)` 都改为 `UART1_Init(uint32_t baudrate)`，保留函数体。原类型会把 921600 截成 4096。当前驱动已配置 8N1。
4. USART1 发送二进制帧期间，关闭或迁移同一串口的 printf。帧内含 00，不能用字符串接口发送。

### User/Core/main.c 示例

保留原有的 `Error_Handler()` 定义，替换文件开头的包含项和 `main()`。下例用固定数据联调。发送成功后才推进计数，失败时记录错误，下一周期重新取样。主循环延迟超过一个周期时跳过错过的周期，避免连续补发。

```c
#include "main.h"
#include "system_clock.h"
#include "uart.h"
#include "packet.h"

static volatile uint32_t invalid_samples;
static volatile uint32_t tx_errors;

int main(void)
{
    uint8_t frame[PACKET_SIZE];
    uint8_t len;
    uint16_t count = 1U;
    uint32_t last, now, elapsed;
    Packet_Data sample = {209, 420, 101325, 120, 235};

    if (HAL_Init() != HAL_OK)
    {
        Error_Handler();
    }
    SystemClock_Config();
    UART1_Init(921600U);
    last = HAL_GetTick();

    while (1)
    {
        now = HAL_GetTick();
        elapsed = now - last;
        if (elapsed >= 50U)
        {
            last += (elapsed / 50U) * 50U;
            /* 实机在此把一组有效测量值复制到 sample。 */
            len = PACKET_Build(&sample, count, frame, sizeof(frame));
            if (len == 0U)
            {
                ++invalid_samples;
            }
            else if (HAL_UART_Transmit(&huart1, frame, len, 5U) == HAL_OK)
            {
                count = (count == 65535U) ? 1U : (uint16_t)(count + 1U);
            }
            else
            {
                ++tx_errors;
            }
        }
    }
}
```

接入真实采集后，移除示例常量。若采集由中断更新，先用双缓冲或短临界区取得一致快照，再在主循环组帧和发送。传感器尚未就绪或数据失效时跳过发送并记录原因。若接收端要求故障时也持续上报，需先约定故障状态和无效值编码，表 1 只给出固定状态 FF。

## 5. 用十六进制抓包验收

用 20.9% 氧气、420 ppm CO₂、101325 Pa 绝压、120 Pa 表压、23.5 ℃ 温度测试。首帧应为以下 22 字节。

```text
AA 55 16 C0 FF 00 65 FF FF 00 D1 01 A4 62 F3 02 70 03 43 00 01 BB
```

- 绝压 `62 F3` 是 25331，解码为 101324 Pa，差 1 Pa 来自分辨率。
- 表压 `02 70` 是 624，解码为 624 × 5 − 3000 = 120 Pa。温度 `03 43` 是 835，解码为 835 ÷ 10 − 60 = 23.5 ℃。
- 测量值不变时，第二帧最后 3 字节应为 `00 02 BC`。检查计数从 `FF FF` 回到 `00 01`，并实测帧起始间隔约 50 ms。
- 在 921600 bps、8N1 下，22 字节理论发送耗时约 0.239 ms。5 ms 是示例的阻塞超时，实际周期还受主循环任务耗时影响。

| 边界测试 | 预期结果 |
|---|---|
| 五项输入依次为 10、400、30000、−3000、−550 | 字节 9～18 为 `00 0A 01 90 1D 4C 00 00 00 32` |
| 五项输入依次为 950、60000、150000、3000、700 | 字节 9～18 为 `03 B6 EA 60 92 7C 04 B0 05 14` |
| 绝压 150001、计数 0、容量 21 或空指针，任一条件成立 | 返回 0，不发送，原缓冲区保持不变 |
