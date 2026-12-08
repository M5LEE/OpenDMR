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

/*
 * OpenDMR, driver: UART0, the programming cable. After OpenDM32 (user/DRV/C7000_DRV.c DHUart0Init(),
 * DHUart0Write(), DHUart1Init(), user/SOURCE/functions/cps.c cpsUart0IRQHandler()); UART1: the GPS (gps.c).
 */

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "hw.h"
#include "hal.h"
#include "systime.h"
#include "uart.h"

// The two UARTs are the same 16550-like block
#define UART0_BASE 0x14030000 // the programming cable
#define UART1_BASE 0x14040000 // the GPS module
#define UART_RBR(b) REG((b) + 0x00)
#define UART_THR(b) REG((b) + 0x00)
#define UART_DLL(b) REG((b) + 0x00)
#define UART_DLH(b) REG((b) + 0x04)
#define UART_IER(b) REG((b) + 0x04)
#define UART_IIR(b) REG((b) + 0x08)
#define UART_FCR(b) REG((b) + 0x08)
#define UART_LCR(b) REG((b) + 0x0c)
#define UART_LSR(b) REG((b) + 0x14)
#define UART_USR(b) REG((b) + 0x7c)
#define IRQ_UART0   12 // vector 44
#define IRQ_UART1   10 // vector 42

#define IER_RECEIVE 0x05 // received data available, receiver line status
#define IER_TX_EMPTY 0x02 // the transmit holding register (with the FIFOs: the FIFO) empty

#define IIR_ID_MASK     0x0F
#define IIR_NONE        0x01
#define IIR_TX_EMPTY    0x02
#define IIR_BUSY        0x07

#define LSR_DATA        0x01u
#define LSR_BREAK_FRAME 0x18u
#define LSR_RX_ERROR    0x1eu
#define LSR_TX_IDLE     0x40u
#define USR_BUSY        0x01u
#define PTT_CABLE_QUIET_MS 1000u

static uart0_rx_handler_t rx0_handler;
static uart_rx_handler_t rx1_handler;
static volatile uint32_t uart0_rx_errors, uart0_breaks, uart0_activity_ms;
static volatile bool uart0_activity_seen;

// uart0_write() asleep while the transmit FIFO is full: given by the interrupt when it is empty
#define PSR_IE      (1UL << 6) // interrupts on (portmacro.h)
#define TX_WAIT_MAX 10         // ms: a missed interrupt, or two writers, cost a moment at most
static StaticSemaphore_t tx_empty_buffer;
static SemaphoreHandle_t tx_empty;

static void RAM_CODE uart0_note_activity(void)
{
    uart0_activity_ms = systime_get_ms();
    uart0_activity_seen = true;
}

static bool RAM_CODE uart0_rx_evidence(uint32_t errors, uint8_t c)
{
    // A physical press grounds the shared UART/PTT line. A zero with only break/framing status can
    // be its initial edge; a valid zero, overrun or any other RX is evidence of cable activity.
    if (c == 0 && errors && !(errors & ~LSR_BREAK_FRAME)) {
        uart0_breaks++;
        return true;
    }
    uart0_note_activity();
    return false;
}

// LSR reads clear line errors. Only cache errors that belong to a queued byte. A line-only
// error is cable activity now, not a sticky veto waiting for an interrupt that may never come.
static uint32_t RAM_CODE uart0_peek_lsr(void)
{
    uint32_t psr = irq_save();
    uint32_t status = UART_LSR(UART0_BASE);
    if (status & LSR_DATA) {
        uart0_rx_errors |= status & LSR_RX_ERROR;
    } else {
        if ((status | uart0_rx_errors) & LSR_RX_ERROR) {
            uart0_note_activity();
        }
        uart0_rx_errors = 0;
    }
    irq_restore(psr);
    return status;
}

// The interrupt controller takes a UART interrupt on the rising edge of its request: the request must be down when
// the handler returns, or no edge comes again (GPS bytes then pile up for good). Each cause the IIR gives is cleared
// until it gives none.
static void RAM_CODE receive(uint32_t base)
{
    uint32_t id;

    while ((id = (UART_IIR(base) & IIR_ID_MASK)) != IIR_NONE) {
        if (id == IIR_BUSY) {
            (void)UART_USR(base);
        } else if (id == IIR_TX_EMPTY) { // asked by uart0_write() only: off again, the writer woken
            BaseType_t woken = pdFALSE;

            UART_IER(base) &= ~IER_TX_EMPTY;
            if (tx_empty) {
                xSemaphoreGiveFromISR(tx_empty, &woken);
                portYIELD_FROM_ISR(woken);
            }
        }
        for (;;) {
            uint32_t status = UART_LSR(base);
            if (base == UART0_BASE) {
                status |= uart0_rx_errors;
                uart0_rx_errors = 0;
            }
            if (!(status & LSR_DATA)) {
                if (base == UART0_BASE && (status & LSR_RX_ERROR)) {
                    uart0_rx_evidence(status & LSR_RX_ERROR, 0xffu); // unpaired error: not evidence of a press
                }
                break;
            }
            uint8_t c = UART_RBR(base);
            if (base == UART0_BASE) {
                bool ptt_break = uart0_rx_evidence(status & LSR_RX_ERROR, c);
                if (rx0_handler) {
                    rx0_handler(c, ptt_break);
                }
            } else if (rx1_handler) {
                rx1_handler(c);
            }
        }
    }
}

static void RAM_CODE uart0_isr(void)
{
    receive(UART0_BASE);
}

static void RAM_CODE uart1_isr(void)
{
    receive(UART1_BASE);
}

// 8N1, FIFOs on, interrupts off (DHUart0Init(), DHUart1Init())
static void setup(uint32_t base, uint32_t baud)
{
    uint32_t divisor = ((clock_apb_hz >> 4) / baud);

    UART_LCR(base) |= (1 << 7);
    UART_DLL(base) = divisor & 0xff;
    UART_DLH(base) = (divisor >> 8) & 0xff;
    UART_LCR(base) &= ~(1 << 7);
    UART_IER(base) = 0x00;
    UART_LCR(base) |= 0x03;                            // 8 bits
    UART_FCR(base) = (0x01 << 6) | (0x02 << 4) | 0x07; // FIFOs reset and on, rx trigger 1, tx trigger 2
}

void uart0_init(uint32_t baud, uart0_rx_handler_t handler)
{
    rx0_handler = handler;
    tx_empty = xSemaphoreCreateBinaryStatic(&tx_empty_buffer);
    setup(UART0_BASE, baud);
    irq_register(IRQ_UART0, uart0_isr);
    UART_IER(UART0_BASE) = IER_RECEIVE;
}

void uart1_init(uint32_t baud, uart_rx_handler_t handler)
{
    rx1_handler = handler;
    setup(UART1_BASE, baud);
    irq_register(IRQ_UART1, uart1_isr);
}

// gpsDataInputStartStop(): off with the FIFOs reset. On: enabled with the interrupts off, then whatever the UART
// requests at once is handled, so the request starts down (receive())
void uart1_receive(bool on)
{
    taskENTER_CRITICAL();

    UART_IER(UART1_BASE) = 0x00;
    UART_FCR(UART1_BASE) = (0x01 << 6) | (0x02 << 4) | 0x07;
    if (on) {
        UART_IER(UART1_BASE) = IER_RECEIVE;
        receive(UART1_BASE);
    }
    taskEXIT_CRITICAL();
}

// A task may sleep there: the scheduler running, not in an interrupt, the interrupts on (not in a critical section,
// not the fault handler, not the firmware update)
static bool RAM_CODE may_sleep(void)
{
    uint32_t psr;

    __asm__ volatile("mfcr %0, psr" : "=r"(psr));
    return (tx_empty != NULL) && ((psr & PSR_IE) != 0) && !xPortIsInsideInterrupt() &&
           (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
}

// The transmit FIFO full: a task sleeps until it is empty (the cable link's task is above the DMR and the software
// receivers: waiting busy, a long reply such as a screenshot took their time and broke the calls), else waits busy
void RAM_CODE uart0_write(const uint8_t *data, uint32_t length)
{
    bool sleep = may_sleep();

    for (uint32_t i = 0; i < length; i++) {
        while ((UART_USR(UART0_BASE) & 0x02) == 0) { // transmit FIFO full
            if (sleep) {
                taskENTER_CRITICAL();
                UART_IER(UART0_BASE) |= IER_TX_EMPTY;
                taskEXIT_CRITICAL();
                (void)xSemaphoreTake(tx_empty, pdMS_TO_TICKS(TX_WAIT_MAX));
            }
        }
        UART_THR(UART0_BASE) = data[i];
    }
}

bool uart0_rx_idle(void)
{
    return !(UART_USR(UART0_BASE) & USR_BUSY) && !(uart0_peek_lsr() & LSR_DATA);
}

// Caller masks IRQs: the FIFO/shift-register state and ISR-maintained evidence are one snapshot.
uart0_ptt_status_t RAM_CODE uart0_ptt_status(uint32_t now, uint32_t *breaks)
{
    // Snapshot USR before LSR: a byte can finish shifting between these MMIO reads.
    uint32_t busy = UART_USR(UART0_BASE) & USR_BUSY;
    uint32_t status = uart0_peek_lsr();
    *breaks = uart0_breaks;
    // This query runs on every input scan, even while idle. Retire an expired event, not
    // just its current age, so it cannot become recent on a later counter cycle.
    if (uart0_activity_seen && now - uart0_activity_ms >= PTT_CABLE_QUIET_MS) {
        uart0_activity_seen = false;
    }
    if (!(status & LSR_TX_IDLE) || uart0_activity_seen) {
        return UART0_PTT_BLOCKED;
    }
    return (busy || (status & LSR_DATA)) ? UART0_PTT_PENDING : UART0_PTT_QUIET;
}

bool RAM_CODE uart0_ptt_quiet(uint32_t now, uint32_t *breaks)
{
    return uart0_ptt_status(now, breaks) == UART0_PTT_QUIET;
}

uint32_t uart0_divisor(uint32_t baud)
{
    return ((clock_apb_hz >> 4) + (baud / 2)) / baud;
}

// The speed changed between two requests: the last reply out first (the transmitter empty), the receiver idle (the
// divisor latch can't be written while the UART is busy)
void uart0_set_divisor(uint32_t divisor)
{
    while (!(uart0_peek_lsr() & LSR_TX_IDLE)) {
        // the transmitter not empty yet
    }
    for (int i = 0; (i < 100000) && (UART_USR(UART0_BASE) & 0x01); i++) {
        // busy
    }
    UART_LCR(UART0_BASE) |= (1 << 7);
    UART_DLL(UART0_BASE) = divisor & 0xff;
    UART_DLH(UART0_BASE) = (divisor >> 8) & 0xff;
    UART_LCR(UART0_BASE) &= ~(1 << 7);
}
