#ifndef USART_DMA_H
#define USART_DMA_H

#include "main.h"

/* ============ 收发方向各自选：1=用DMA；0=不用DMA（阻塞发/中断收） ============ */
#define HW_USART_TX_USE_DMA     1U
#define HW_USART_RX_USE_DMA     0U

/* ============ 接收缓冲区大小 ============ */
#define USART_DMA_RX_BUF_SIZE  ((uint16_t)64U)

HAL_StatusTypeDef USART_Init(uint32_t baud);                     /* 初始化USART1（含发送DMA）。 */
HAL_StatusTypeDef USART_Send(const uint8_t *data, uint16_t len); /* 发送数据；DMA发送要求data在完成前保持有效。 */
HAL_StatusTypeDef USART_StartReceive(void);                      /* 启动接收（DMA用HAL ReceiveToIdle_DMA）。 */

#if HW_USART_RX_USE_DMA
uint8_t USART_FrameReady(void);                                  /* 1=有一帧待取。 */
uint16_t USART_ReadFrame(uint8_t *buf, uint16_t size);           /* 取一帧，返回长度；无帧或buf小返回0。 */
#endif

#endif
