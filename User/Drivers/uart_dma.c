#include "main.h"
#include "hw_dma.h"
#include "uart_dma.h"

#define USART_TX_TIMEOUT_MS     100U /* 阻塞发送超时时间（不用TX DMA时用） */

static UART_HandleTypeDef s_huart1 = {0};

#if HW_USART_TX_USE_DMA
static DMA_HandleTypeDef s_hdma_tx = {0};            /* DMA1_Channel4 */
#endif

#if HW_USART_RX_USE_DMA
static DMA_HandleTypeDef s_hdma_rx = {0};            /* DMA1_Channel5 */
static uint8_t s_rx_buf[USART_DMA_RX_BUF_SIZE] = {0};     /* DMA循环接收缓冲 */
static uint8_t s_frame_buf[USART_DMA_RX_BUF_SIZE] = {0};  /* 整理后的线性帧缓冲 */
static volatile uint16_t s_rx_last = 0U;                  /* 上一帧结束位置（下标） */
static volatile uint16_t s_frame_len = 0U;                /* 当前帧长度 */
static volatile uint8_t s_frame_ready = 0U;               /* 1=有新帧待取 */
#else
static uint8_t s_rx_byte = 0U;                       /* 不用DMA：逐字节中断收 */
#endif

static HAL_StatusTypeDef USART_GpioUartInit(uint32_t baud)
{
    HAL_StatusTypeDef status;
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_USART1_CLK_ENABLE();                  /* 使能USART1时钟。 */
    __HAL_RCC_GPIOA_CLK_ENABLE();                   /* 使能GPIOA时钟。 */

    gpio.Pin = GPIO_PIN_9;                          /* TX：复用推挽 50MHz。 */
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_10;                         /* RX：浮空输入。 */
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &gpio);

    s_huart1.Instance = USART1;
    s_huart1.Init.BaudRate = baud;
    s_huart1.Init.WordLength = UART_WORDLENGTH_8B;  /* 8位数据位。 */
    s_huart1.Init.StopBits = UART_STOPBITS_1;       /* 1位停止位。 */
    s_huart1.Init.Parity = UART_PARITY_NONE;        /* 无校验位。 */
    s_huart1.Init.Mode = UART_MODE_TX_RX;           /* 发送/接收模式。 */
    s_huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;  /* 无硬件流控制。 */
    s_huart1.Init.OverSampling = UART_OVERSAMPLING_16; /* 16倍过采样。 */

    status = HAL_UART_Init(&s_huart1);
    if (status == HAL_OK)
    {
        HAL_NVIC_SetPriority(USART1_IRQn, 5U, 0U);
        HAL_NVIC_EnableIRQ(USART1_IRQn);
    }
    else
    {
        ; /* no deal with */
    }

    return status;
}

#if HW_USART_TX_USE_DMA

/* 初始化USART1发送DMA。 */
static HAL_StatusTypeDef USART_TxDmaSetup(void)
{
    HAL_StatusTypeDef status;
    DMA_InitTypeDef dinit = {0};

    dinit.Direction = DMA_MEMORY_TO_PERIPH;          /* 内存到外设。 */
    dinit.PeriphInc = DMA_PINC_DISABLE;              /* 外设地址不递增。 */
    dinit.MemInc = DMA_MINC_ENABLE;
    dinit.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    dinit.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    dinit.Mode = DMA_NORMAL;                         /* 发完即止，普通模式。 */
    dinit.Priority = DMA_PRIORITY_MEDIUM;

    status = HWDMA_Config(DMA1_Channel4, &s_hdma_tx, &dinit); /* 配置DMA1_Channel4。 */
    if (status == HAL_OK)
    {
        __HAL_LINKDMA(&s_huart1, hdmatx, s_hdma_tx);  /* 关联DMA句柄到UART句柄。 */
        HAL_NVIC_SetPriority(DMA1_Channel4_IRQn, 5U, 0U);
        HAL_NVIC_EnableIRQ(DMA1_Channel4_IRQn);       /* 开DMA发送通道中断。 */
    }
    else
    {
        ; /* no deal with */
    }
    return status;
}
#endif

/* 初始化USART1：串口本体 + 发送DMA（按宏）。接收由 USART_StartReceive 启动。 */
HAL_StatusTypeDef USART_Init(uint32_t baud)
{
    HAL_StatusTypeDef status;

    status = USART_GpioUartInit(baud);
#if HW_USART_TX_USE_DMA
    if (status == HAL_OK)
    {
        status = USART_TxDmaSetup();
    }
    else
    {
        ; /* 串口未就绪，不再配置DMA。 */
    }
#endif
    return status;
}

/* 发送数据。DMA发送时 data 需在发送完成前保持有效。 */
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
        status = HAL_BUSY;               /* 上一帧没发完，防重入 */
    }
    else
    {
        status = HAL_UART_Transmit_DMA(&s_huart1, data, len); /* DMA发送。 */
    }
#else
    else
    {
        status = HAL_UART_Transmit(&s_huart1, (uint8_t *)data, len, USART_TX_TIMEOUT_MS);
    }
#endif
    return status;
}

/* 启动接收：DMA 用 HAL 的 ReceiveToIdle_DMA（内部自动开IDLE中断），否则逐字节中断。 */
HAL_StatusTypeDef USART_StartReceive(void)
{
    HAL_StatusTypeDef status = HAL_OK;
#if HW_USART_RX_USE_DMA
    {
        DMA_InitTypeDef dinit = {0};

        if (HWDMA_GetHandle(DMA1_Channel5) == NULL)
        {
            dinit.Direction = DMA_PERIPH_TO_MEMORY;
            dinit.PeriphInc = DMA_PINC_DISABLE;
            dinit.MemInc = DMA_MINC_ENABLE;
            dinit.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
            dinit.MemDataAlignment = DMA_MDATAALIGN_BYTE;
            dinit.Mode = DMA_CIRCULAR;       /* 循环收，不停不重启。 */
            dinit.Priority = DMA_PRIORITY_HIGH;

            status = HWDMA_Config(DMA1_Channel5, &s_hdma_rx, &dinit);
            if (status == HAL_OK)
            {
                __HAL_LINKDMA(&s_huart1, hdmarx, s_hdma_rx);
                HAL_NVIC_SetPriority(DMA1_Channel5_IRQn, 5U, 0U);
                HAL_NVIC_EnableIRQ(DMA1_Channel5_IRQn);
            }
            else
            {
                ; /* 通道登记失败，沿用 status */
            }
        }
        else if (HWDMA_GetHandle(DMA1_Channel5) != &s_hdma_rx)
        {
            status = HAL_BUSY;               /* 该通道被别的模块占用 */
        }
        else
        {
            ; /* 本模块已登记过 */
        }

        if (status == HAL_OK)
        {
            s_rx_last = 0U;
            s_frame_len = 0U;
            s_frame_ready = 0U;
            /* ReceiveToIdle_DMA 内部会清IDLE标志并打开IDLE中断。 */
            status = HAL_UARTEx_ReceiveToIdle_DMA(&s_huart1, s_rx_buf, USART_DMA_RX_BUF_SIZE);
        }
        else
        {
            ; /* 配置失败 */
        }
    }
#else
    status = HAL_UART_Receive_IT(&s_huart1, &s_rx_byte, 1U); /* 逐字节中断收。 */
#endif
    return status;
}

/* 串口中断：IDLE/错误/收发事件全部交给HAL分发到回调。 */
void USART1_IRQHandler(void)
{
    HAL_UART_IRQHandler(&s_huart1);
}

#if HW_USART_TX_USE_DMA
/* DMA1通道4中断：USART1_TX完成/半完成/错误 -> 回调HAL更新UART状态。 */
void DMA1_Channel4_IRQHandler(void)
{
    DMA_HandleTypeDef *hdma = HWDMA_GetHandle(DMA1_Channel4);
    if (hdma != NULL)
    {
        HAL_DMA_IRQHandler(hdma);
    }
}
#endif

#if HW_USART_RX_USE_DMA
/* DMA1通道5中断：USART1_RX。 */
void DMA1_Channel5_IRQHandler(void)
{
    DMA_HandleTypeDef *hdma = HWDMA_GetHandle(DMA1_Channel5);
    if (hdma != NULL)
    {
        HAL_DMA_IRQHandler(hdma);
    }
}

/* HAL的IDLE/TC事件回调：Size为DMA当前写入位置，按差值切出上一帧。 */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    uint16_t pos;           /* 当前DMA写入位置（下标） */
    uint16_t frame_len;     /* 帧长度 */
    uint16_t first_len;     /* 第一部分长度 */
    uint16_t second_len;    /* 第二部分长度 */
    uint16_t i;             /* 循环变量 */

    if (huart->Instance == USART1)
    {
        if (huart->RxEventType != HAL_UART_RXEVENT_HT) /* 忽略半传输事件 */
        {
            pos = Size;
            if (pos != s_rx_last)
            {
                if (pos > s_rx_last)
                {
                    frame_len = (uint16_t)(pos - s_rx_last);   /* 帧长度 */
                    /* 拷贝数据到帧缓冲区 */
                    for (i = 0U; i < frame_len; i++)
                    {
                        s_frame_buf[i] = s_rx_buf[s_rx_last + i];
                    }
                }
                else
                {
                    first_len = (uint16_t)(USART_DMA_RX_BUF_SIZE - s_rx_last); /* 第一部分长度 */
                    second_len = pos;                                          /* 第二部分长度 */
                    frame_len = (uint16_t)(first_len + second_len);             /* 帧长度 */
                    /* 拷贝第一部分数据到帧缓冲区 */
                    for (i = 0U; i < first_len; i++)
                    {
                        s_frame_buf[i] = s_rx_buf[s_rx_last + i];
                    }
                    /* 拷贝第二部分数据到帧缓冲区 */
                    for (i = 0U; i < second_len; i++)
                    {
                        s_frame_buf[first_len + i] = s_rx_buf[i];
                    }
                }
                s_frame_len = frame_len; /* 帧长度 */
                s_frame_ready = 1U;      /* 有新帧待取 */
                if (pos >= USART_DMA_RX_BUF_SIZE)
                {
                    s_rx_last = 0U;
                }
                else
                {
                    s_rx_last = pos;
                }
            }
            else
            {
                ; /* 无新数据 */
            }
        }
        else
        {
            ; /* 忽略半传输事件 */
        }
    }
    else
    {
        ; /* 其它串口不处理 */
    }
}

/* 是否有新帧待取：1=有。 */
uint8_t USART_FrameReady(void)
{
    return s_frame_ready;
}

/* 取一帧，返回实际拷贝长度；buf不够大或暂无帧返回0（帧保留）。 */
uint16_t USART_ReadFrame(uint8_t *buf, uint16_t size)
{
    uint16_t len = 0U;
    uint16_t i;

    if (buf != NULL)
    {
        if ((s_frame_ready != 0U) && (size >= s_frame_len))
        {
            len = s_frame_len;
            for (i = 0U; i < len; i++)
            {
                buf[i] = s_frame_buf[i];
            }
            s_frame_len = 0U;
            s_frame_ready = 0U;
        }
        else
        {
            ; /* 无帧或缓冲不够 */
        }
    }
    return len;
}
#else
/* 逐字节中断收：每收 1 字节回调一次，重挂继续收。 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1)
    {
        uint8_t byte = s_rx_byte; /* 取出接收字节，避免被中断覆盖。 */
        (void)byte;
        (void)HAL_UART_Receive_IT(huart, &s_rx_byte, 1U); /* 重挂继续收。 */
    }
    else
    {
        ; /* no deal with */
    }
    return;
}
#endif

/* 串口错误（溢出/帧错等）：HAL 会中止接收，这里重新挂起。 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1)
    {
        (void)USART_StartReceive();
    }
    else
    {
        ; /* no deal with */
    }
}
