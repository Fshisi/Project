#include "packet.h"
#include "main.h"
#include "uart.h"

/* 描述符：帧长 + 循环计数/校验和位置，固定字节位置由它推出 */
typedef struct
{
    uint8_t len;      /* 帧总长，字节数 */
    uint8_t cnt_idx;  /* 循环计数首字节下标 */
    uint8_t cnt_len;  /* 循环计数字节数，1 或 2 */
    uint8_t sum_idx;  /* 校验和字节下标，恒为帧尾 */
} Packet_Tpl;