// Debug serial port driver for the SH7021 SCI.
//
// Taken from the loopy-homebrew-template by Kasami, used under the zlib
// licence -- see LICENSE-loopy-template.txt and NOTICE.md.
//
// ALTERED from the original for loopy-sopwith: serial_write() waits a bounded
// number of iterations for TDRE rather than spinning forever, so a missing or
// unmodelled serial port cannot hang the game on its first debug message.

#define SH7021_SCI_SHORT_NAMES
#define SH7021_PFC_SHORT_NAMES
#define SH7021_INTC_SHORT_NAMES
#include "loopy.h"

#define SERIAL_BUFFER_SIZE 64

static volatile char serialBuffer[SERIAL_BUFFER_SIZE];
static volatile int serialBufferWrite = 0;
static volatile int serialBufferRead = 0;

static void getSerialDivisor(int baud, int* div, int* cks) {
	// Sets divisor N (0..255) and clock source n (0..3)
	// where output rate is B = F_CPU / (32 x 4^n x (N+1))
	// Supports standard rates up to 38400baud at F_CPU=16M
	int _div, _cks;
	if(baud > 2000) {
		_cks = 0;
		_div = (((F_CPU / (baud*16))+1) / 2) - 1;
	} else {
		_cks = 3;
		_div = (((F_CPU / (baud*64*16))+1) / 2) - 1;
	}
	if(_div < 0) _div = 0;
	if(_div > 255) _div = 255;
	*div = _div;
	*cks = _cks;
}

static void serial_configure(int baud) {
	int div, cks;
	getSerialDivisor(baud, &div, &cks);
	PBCR1 = (PBCR1 & 0xFFF0) | 0x000A;
	SMR0 = 0x00 | cks;
	BRR0 = div;
}

// Transmit only, for LP_ClockCalibrate's probe (lp_clock.c). Receiving would
// mean giving SCI0 an interrupt priority in IPRD, and LoopyMSE asserts on any
// INTC register but IPRC, so serial_begin would stop the emulator dead.
// (From loopy-maniac.)
void serial_begin_tx(int baud) {
	serial_configure(baud);
	SCR0 = 0x20; // Transmit enable only; no receiver, no interrupts
	SSR0; SSR0 = 0x80; // Clear all flags except TDRE
}

void serial_begin(int baud) {
	// Set up for 8N1 full duplex
	serial_configure(baud);
	SCR0 = 0x70; // Enable transmit, receive, receive interrupts
	SSR0; SSR0 = 0x80; // Clear all flags except TDRE
	// Set nonzero interrupt priority for SCI0
	IPRD = (IPRD & 0xFFF0) | 0x000F;
}

void serial_write(char c) {
	// Bounded wait: with nothing attached to the port (and under emulators
	// that do not model the SCI at all) TDRE may never assert, and an
	// unbounded spin here would hang the game on its first debug message.
	// Dropping the character is the right trade for a debug channel.
	unsigned long spin = 0;
	while(!(SSR0 & 0x80)) {
		if(++spin > 100000UL) return;
	}
	TDR0 = c; // Set serial data
	SSR0 &= 0x7F; // Send data
}

void serial_print(char *s) {
	while(*s) serial_write(*s++);
}

int serial_available() {
	return (SERIAL_BUFFER_SIZE + serialBufferWrite - serialBufferRead) % SERIAL_BUFFER_SIZE;
}

char serial_read() {
	if(serialBufferWrite == serialBufferRead) return 0;
	char c = serialBuffer[serialBufferRead];
	serialBufferRead = (serialBufferRead+1) % SERIAL_BUFFER_SIZE;
	return c;
}

__attribute__((interrupt_handler))
__attribute__((section(".smallfunc")))
void serial_isrRxI0() {
	char c = (char)RDR0;
	SSR0; SSR0 &= 0xBF; // Clear RDRF flag
	int serialBufferWriteNew = (serialBufferWrite+1) % SERIAL_BUFFER_SIZE;
	if(serialBufferWriteNew != serialBufferRead) {
		serialBuffer[serialBufferWrite] = c;
		serialBufferWrite = serialBufferWriteNew;
	}
}

__attribute__((interrupt_handler))
__attribute__((section(".smallfunc")))
void serial_isrERI0() {
	SSR0; SSR0 &= 0xC7; // Clear error flags
}
