# uart_dma 代码检查与修改清单

> 检查对象：`User/Drivers/uart_dma.c`、`User/Drivers/uart_dma.h`（以及工程配置 `Project/Code_Template.uvprojx`、`User/Core/main.c` 的相关接入）
> 检查时间：2026-12-15
> 验证方式：用工程同款 Keil armcc（`--c99 --cpu Cortex-M3 -D USE_HAL_DRIVER -D STM32F103xB`）分别编译当前文件和临时把 `HW_USART_RX_USE_DMA` 改成 1 的副本（未改动你的源码）。

---

## 一、已经改对的项（无需再动）

| 位置 | 状态 | 说明 |
| --- | --- | --- |
| `uart_dma.c:82` | ✅ | `HWDMA_Config(DMA1_Channel4, &s_hdma_tx, &dinit)` 参数顺序已改对 |
| `uart_dma.c:86-87` | ✅ | 已加 `DMA1_Channel4_IRQn` 的 NVIC 优先级与使能 |
| `uart_dma.c:107` | ✅ | 忙判断已改为 `s_huart1.gState != HAL_UART_STATE_READY` |
| `uart_dma.c:202-206` | ✅ | 已增加 `DMA1_Channel4_IRQHandler` |
| `uart_dma.c:153-181` | ✅（语法） | 删掉了多余的 `else`，花括号配平，`HAL_UART_IRQHandler` 已移到 `if(IDLE)` 外 |
| `uart_dma.c:18-25` | ⚠️ | 已加 `USART_Init`，但**位置放错，当前编译不过**，见下面 P0-1 |

**当前编译结果（TX=1, RX=0）：2 errors, 6 warnings**，全部出在 P0-1。

---

## 二、P0：当前编译不过，必须先改

### P0-1 `USART_Init` 定义在了两个 static 函数之前（`uart_dma.c:18-25`）

**现象（armcc 报错）：**
```
line 20: Warning: #223-D: function "USART_GpioUartInit" declared implicitly
line 22: Warning: #223-D: function "USART_TxDmaSetup" declared implicitly
line 27: Error: #159: declaration is incompatible with previous "USART_GpioUartInit" (declared at line 20)
line 69: Error: #159: declaration is incompatible with previous "USART_TxDmaSetup" (declared at line 22)
```
C99 不允许先调用、后定义 static 函数：编译器在 20/22 行把未声明的函数当成隐式 `int()`，到下面看到真正的 `static HAL_StatusTypeDef ...` 就报类型冲突。

**改法（二选一，推荐 A）：**

A. 把 `USART_Init` 整段剪走，粘贴到 `USART_TxDmaSetup` 的 `#endif`（约 95 行）之后：

```c
/* 放在 USART_TxDmaSetup 定义结束的 #endif 之后 */
HAL_StatusTypeDef USART_Init(uint32_t baud)
{
    HAL_StatusTypeDef status = USART_GpioUartInit(baud);
#if HW_USART_TX_USE_DMA
    if (status == HAL_OK)
    {
        status = USART_TxDmaSetup();
    }
#endif
    return status;
}
```

B. 保留 `USART_Init` 在文件前部，在文件顶部（`static UART_HandleTypeDef s_huart1` 之前或之后）补两个前置声明：

```c
static HAL_StatusTypeDef USART_GpioUartInit(uint32_t baud);
#if HW_USART_TX_USE_DMA
static HAL_StatusTypeDef USART_TxDmaSetup(void);
#endif
```

**自检：** 重新编译，`0 Error(s), 0 Warning(s)`。

### P0-2 `USART_Send` 缺少 `len == 0` 判断和“TX 不用 DMA”分支（`uart_dma.c:98-117`）

两个问题：
1. `HW_USART_TX_USE_DMA == 0` 时，`#if` 后面没有 `#else`，`data != NULL` 会直接 `return status;`，而 `status` 未初始化（未定义行为 + 编译器警告）；注释说的“阻塞发”也没有实现。
2. `len == 0` 没判断，交给 HAL 会返回 `HAL_ERROR`，但建议入口统一挡掉。

**改法：**

```c
#define USART_TX_TIMEOUT_MS     100U   /* 放在文件顶部宏定义区 */

HAL_StatusTypeDef USART_Send(const uint8_t *data, uint16_t len)
{
    HAL_StatusTypeDef status;

    if ((data == NULL) || (len == 0U))
    {
        status = HAL_ERROR;
    }
#if HW_USART_TX_USE_DMA
    else if (s_huart1.gState != HAL_UART_STATE_READY)
    {
        status = HAL_BUSY;
    }
    else
    {
        status = HAL_UART_Transmit_DMA(&s_huart1, data, len);
    }
#else
    else
    {
        status = HAL_UART_Transmit(&s_huart1, (uint8_t *)data, len, USART_TX_TIMEOUT_MS);
    }
#endif
    return status;
}
```

**自检：** 把 `HW_USART_TX_USE_DMA` 临时改成 `0U` 也能编译且无未初始化警告。

---

## 三、P1：当前配置（TX=1, RX=0）下功能仍不完整

### P1-1 `uart_dma.c:50` 附近补 `Init.OverSampling`

```c
s_huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
s_huart1.Init.OverSampling = UART_OVERSAMPLING_16;   /* 新增，和 uart.c 保持一致 */
```
F1 上 0 等价于 `UART_OVERSAMPLING_16`，功能不影响，但 `assert_param` 打开时会报警，建议补上。

### P1-2 `DMA1_Channel4_IRQHandler` 没有用宏包起来（`uart_dma.c:202-206`）

现在无论 `HW_USART_TX_USE_DMA` 是 0 还是 1 都会编译该函数并占用中断向量。建议外层包 `#if HW_USART_TX_USE_DMA ... #endif`，或者直接挪到 TX 的 `#if` 块内（例如放在 `USART_TxDmaSetup` 后面），保持“TX 不启用 DMA 就不链接该中断”的对称性。

### P1-3 `main.c` 还没有接入新驱动（`User/Core/main.c`）

当前 `main.c` 只调用了 `HAL_Init` 和 `SystemClock_Config`，`USART_Init` / `USART_StartReceive` / `USART_Send` 都没有调用。修改思路：

```c
#include "uart_dma.h"

int main(void)
{
    ...
    SystemClock_Config();
    if (USART_Init(115200U) != HAL_OK)
    {
        Error_Handler();
    }
    (void)USART_StartReceive();
    while (1)
    {
        if (s_huart1_busy_check...) { }   /* 见下 */
    }
}
```
发送示例（DMA 发送完成前不能改缓冲区，缓冲区必须是 `static` 或全局，不能是局部数组）：

```c
static const uint8_t s_tx_test[] = "hello\r\n";
...
if (USART_Send(s_tx_test, (uint16_t)(sizeof(s_tx_test) - 1U)) == HAL_OK)
{
    /* 已开始发送，等发完（或做非阻塞状态机） */
}
```
> `s_huart1` 是 `uart_dma.c` 内部 static，main 不能用 `gState` 直接判断，所以主循环用 `USART_Send` 的返回值（`HAL_OK` / `HAL_BUSY`）决定是否重试即可。

### P1-4 工程文件还没切换（`Project/Code_Template.uvprojx`）

现状：
- 工程里包含的是旧的 `uart.c`（556-558 行），**没有** `uart_dma.c`，也没有 `packet.c` → 新代码不会被编译；
- 而 `uart.c` 与 `uart_dma.c` 同时加入工程会重复定义：`USART1_IRQHandler`、`HAL_UART_RxCpltCallback`（RX=0 时）、`HAL_UART_ErrorCallback`（补完 P1-8 后）。

修改步骤：
1. Keil 工程树里对 `uart.c` 执行 Remove File from Group（从构建中移除，文件保留在磁盘）。
2. 把 `User/Drivers/uart_dma.c` 加入 `Drivers` 组（`uart_dma.h` 在 IncludePath 已覆盖的 `..\User\Drivers` 下，不必单独加头文件）。
3. 用到数据包模块时再加入 `User/App/packet.c`（`packet.c:3` 里 `#include "uart.h"` 目前只是空壳引用，若不再用旧接口可改/删这一行）。
4. `fputc` 原来在 `uart.c:291`，移除后 `printf` 会没有输出；需要时在 `uart_dma.c` 补：

```c
int fputc(int ch, FILE *f)
{
    uint8_t c = (uint8_t)ch;
    (void)f;
    (void)HAL_UART_Transmit(&s_huart1, &c, 1U, 100U);
    return ch;
}
```
（需要 `#include <stdio.h>`。）

### P1-5 DMA 发送的缓冲区生命周期（使用约束，不是代码错误）

`USART_Send` 直接把 `data` 指针交给 DMA，函数返回后 DMA 仍在读这块内存。调用方必须保证缓冲区在发送完成前有效（`static` / 全局常量），不能传函数内的局部数组。头文件注释里也建议注明这一点。

---

## 四、P1：打开 `HW_USART_RX_USE_DMA = 1` 之前必须补的

下面几项在 RX=0 时被 `#if` 屏蔽，不会报错；一旦把宏改成 1，问题就会暴露。

### P1-6 `USART_StartReceive` 未做通道重复登记保护（`uart_dma.c:135-139`）

`HWDMA_Config(DMA1_Channel5, ...)` 每次都调用；第二次调用 `USART_StartReceive` 时 `s_chan_map[4].handle != NULL` 会返回 `HAL_BUSY`，接收无法重启。改法：

```c
if (HWDMA_GetHandle(DMA1_Channel5) == NULL)
{
    status = HWDMA_Config(DMA1_Channel5, &s_hdma_rx, &dinit);
    if (status == HAL_OK)
    {
        __HAL_LINKDMA(&s_huart1, hdmarx, s_hdma_rx);
        HAL_NVIC_SetPriority(DMA1_Channel5_IRQn, 5U, 0U);
        HAL_NVIC_EnableIRQ(DMA1_Channel5_IRQn);
    }
}
else if (HWDMA_GetHandle(DMA1_Channel5) != &s_hdma_rx)
{
    status = HAL_BUSY;
}
```

### P1-7 通道 5 的 DMA 中断未接（缺 NVIC + IRQHandler）

`HAL_UART_Receive_DMA` 会配置 DMA 的 TC/HT/TE 中断位，但 NVIC 没开、向量函数没写（上面 P1-6 已含 NVIC）。再在文件里补：

```c
#if HW_USART_RX_USE_DMA
void DMA1_Channel5_IRQHandler(void)
{
    DMA_HandleTypeDef *hdma = HWDMA_GetHandle(DMA1_Channel5);
    if (hdma != NULL)
    {
        HAL_DMA_IRQHandler(hdma);
    }
}
#endif
```

### P1-8 首次启动时没有打开 IDLE 中断（死锁点，`uart_dma.c:139`、`173`）

现在 `__HAL_UART_ENABLE_IT(&s_huart1, UART_IT_IDLE)` 只写在 IDLE 中断内部（173 行），但 `HAL_UART_Receive_DMA()` 走 `ReceptionType = STANDARD`，**不会置 `IDLEIE`**（HAL 源码 `UART_Start_Receive_DMA` 只开 PEIE/EIE/DMAR）。结果：第一次 IDLE 永远不来，173 行永远执行不到。

改法：在 `USART_StartReceive` 里 `HAL_UART_Receive_DMA` 成功后打开，同时启动前清一次旧标志（在 `HAL_UART_Receive_DMA` 之前清，避免读 DR 和 DMA 抢数据）：

```c
__HAL_UART_CLEAR_IDLEFLAG(&s_huart1);
status = HAL_UART_Receive_DMA(&s_huart1, s_rx_buf, USART_DMA_RX_BUF_SIZE);
if (status == HAL_OK)
{
    __HAL_UART_ENABLE_IT(&s_huart1, UART_IT_IDLE);
}
```

### P1-9 IDLE 内 `AbortReceive` + 重启的收帧方式有问题（`uart_dma.c:161-173`）

问题：
1. 配置的是 `DMA_CIRCULAR` 循环模式，本来不需要每帧重启；
2. `HAL_UART_AbortReceive` 内部调用阻塞的 `HAL_DMA_Abort`（在中断里等 EN 位清零），中断耗时；
3. 中止到重启之间到达的字节会丢；
4. `frame_len` 算完后只进了空 `if`（165 行只有注释），数据没被保存，紧接着 Abort + 重启把缓冲清空，等于什么都没收到。

**建议改法（循环模式 + 位置差，不重启）：**

```c
/* 文件顶部（RX DMA 区）增加： */
static uint8_t  s_frame_buf[USART_DMA_RX_BUF_SIZE] = {0};
static volatile uint16_t s_rx_last = 0U;     /* 上帧末尾下标 */
static volatile uint16_t s_frame_len = 0U;
static volatile uint8_t  s_frame_ready = 0U;

/* USART1_IRQHandler 的 IDLE 分支改为： */
if (__HAL_UART_GET_FLAG(&s_huart1, UART_FLAG_IDLE) != RESET)
{
    __HAL_UART_CLEAR_IDLEFLAG(&s_huart1);

    pos = (uint16_t)(USART_DMA_RX_BUF_SIZE - __HAL_DMA_GET_COUNTER(s_huart1.hdmarx));
    if (pos >= USART_DMA_RX_BUF_SIZE)
    {
        pos = 0U;                         /* 计数为 0 表示刚好满一圈 */
    }
    if (pos != s_rx_last)
    {
        if (pos > s_rx_last)
        {
            frame_len = (uint16_t)(pos - s_rx_last);
            for (i = 0U; i < frame_len; i++)
            {
                s_frame_buf[i] = s_rx_buf[s_rx_last + i];
            }
        }
        else
        {
            /* 跨缓冲尾部回绕：分两段拷贝 */
            first_len = (uint16_t)(USART_DMA_RX_BUF_SIZE - s_rx_last);
            second_len = pos;
            frame_len = (uint16_t)(first_len + second_len);
            for (i = 0U; i < first_len; i++)
            {
                s_frame_buf[i] = s_rx_buf[s_rx_last + i];
            }
            for (i = 0U; i < second_len; i++)
            {
                s_frame_buf[first_len + i] = s_rx_buf[i];
            }
        }
        s_frame_len = frame_len;
        s_frame_ready = 1U;
        s_rx_last = pos;
    }
}
```
`USART_StartReceive` 每次启动前把 `s_rx_last / s_frame_len / s_frame_ready` 清零。
> 删除 171-173 行的 Abort / 重启 / 再次开 IDLE（开 IDLE 已挪到 P1-8 的启动处）。

上层取帧接口（头文件和 `.c` 都加，只有 `RX_USE_DMA=1` 时有效）：

```c
/* uart_dma.h，在 #if HW_USART_RX_USE_DMA 内 */
uint8_t  USART_FrameReady(void);
uint16_t USART_ReadFrame(uint8_t *buf, uint16_t size); /* 无帧或 buf 不够返回 0，帧保留 */

/* uart_dma.c */
uint8_t USART_FrameReady(void)
{
    return s_frame_ready;
}

uint16_t USART_ReadFrame(uint8_t *buf, uint16_t size)
{
    uint16_t len = 0U;
    uint16_t i;

    if ((buf != NULL) && (s_frame_ready != 0U) && (size >= s_frame_len))
    {
        len = s_frame_len;
        for (i = 0U; i < len; i++)
        {
            buf[i] = s_frame_buf[i];
        }
        s_frame_len = 0U;
        s_frame_ready = 0U;
    }
    return len;
}
```

### P1-10 缺少 `HAL_UART_ErrorCallback`，串口出错后接收不会恢复

HAL 在 ORE（溢出）/FE 等错误时会中止接收（中断收直接 `UART_EndRxTransfer`；DMA 收还会关 `DMAR`）并调用错误回调，不重挂就永久收不到。加：

```c
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1)
    {
        (void)USART_StartReceive();   /* 重新挂起接收 */
    }
}
```
- RX=0 时 HAL 已把 `RxState` 置 READY，重调 `HAL_UART_Receive_IT` 可恢复；
- RX=1 时 HAL 错误路径会先做 DMA abort 再回调，此时 `DMAR` 已关、状态 READY，重调 `USART_StartReceive` 可恢复（依赖 P1-6 的重复登记保护）。

### P1-11 RX DMA 的边界情况：单帧刚好 64 字节会漏帧

`USART_DMA_RX_BUF_SIZE` 是 64，若一帧正好 64 字节，DMA 计数回绕到 0，`pos == s_rx_last == 0`，会被当成“无新数据”漏掉。建议：
- 缓冲区留余量（如帧最大 60 字节时用 64），或
- 协议层用长度字段判帧，不单靠 IDLE。

---

## 五、改完后的自检顺序

1. `HW_USART_TX_USE_DMA=1, HW_USART_RX_USE_DMA=0` → 编译 0 error / 0 warning；
2. TX=0, RX=0 / TX=0, RX=1 / TX=1, RX=1 三种组合也各编一次（重点看未初始化和函数未引用警告）；
3. 工程中移除 `uart.c`、加入 `uart_dma.c`，`main.c` 调 `USART_Init(115200)` + `USART_StartReceive()`；
4. 用串口助手：连续调用 `USART_Send`，确认第一帧之后能继续发（`HAL_BUSY` 重试后成功）、且不会卡死；
5. 若开 RX DMA：把 `HW_USART_RX_USE_DMA` 改 1，测短帧、连续两帧、跨 64 字节回绕帧、以及出错（人为短接/波特率不匹配）后恢复。
