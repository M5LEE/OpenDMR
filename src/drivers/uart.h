/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef DM32_UART_H
#define DM32_UART_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*uart_rx_handler_t)(uint8_t c); // called from the interrupt for each byte received
typedef void (*uart0_rx_handler_t)(uint8_t c, bool ptt_break); // an isolated shared-line BREAK is not a command

// UART0: the programming cable (115200 8N1)
void uart0_init(uint32_t baud, uart0_rx_handler_t handler);
void uart0_write(const uint8_t *data, uint32_t length);
bool uart0_rx_idle(void); // no UART activity and no received byte waiting for its interrupt
typedef enum { UART0_PTT_BLOCKED, UART0_PTT_PENDING, UART0_PTT_QUIET } uart0_ptt_status_t;
uart0_ptt_status_t uart0_ptt_status(uint32_t now, uint32_t *breaks); // caller holds the IRQ mask
bool uart0_ptt_quiet(uint32_t now, uint32_t *breaks); // serial evidence since the last idle PTT sample, IRQs masked
void uart0_set_divisor(uint32_t divisor); // baud = 84 MHz / 16 / divisor, once what was written has gone out
uint32_t uart0_divisor(uint32_t baud);    // the divisor of a baud rate

// UART1: the GPS module (9600 8N1, receive only); uart1_init() leaves the receive interrupt off
void uart1_init(uint32_t baud, uart_rx_handler_t handler);
void uart1_receive(bool on);

#endif
