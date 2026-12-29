//              ---- rtl8139.h ----
// this source code (making up part of the rtl8139 driver)
// is copyright 2006-2007 Scott Parlane, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#ifndef rtl8139_h
#define rtl8139_h

#include <pthread.h>
#include "sys/types.h"
#include "net/net.h"

#define RTL_VENDOR 0x10EC
#define RTL_DEVICE 0x8139

// Its registers
#define IDR0    0x00 // (the MAC address)
#define MAR0    0x08 // (which multicasts to receive)
#define TSD0    0x10 // (one for each of the transmit buffers, and TSAD is where it is)
#define TSAD0   0x20
#define RBSTART 0x30
#define CR      0x37
#define CAPR    0x38
#define IMR     0x3C
#define ISR     0x3E
#define TCR     0x40
#define RCR     0x44
#define RXMISS  0x4C
#define CR9346  0x50
#define CONFIG1 0x52
#define CONFIG4 0x55
#define MULINT  0x5C

// Command register
#define CR_RST          0x10
#define CR_RE           0x08
#define CR_TE           0x04
#define CR_BUFE         0x01

// CR9346: whether the configuration registers can be written
#define CR9346_LOCK     0x00
#define CR9346_UNLOCK   0xC0

#define CONFIG1_LEDS    0x30
#define CONFIG1_DVRLOAD 0x20 // (there's a driver)
#define CONFIG4_FIFO    0x80 // clear the receive FIFO when it overflows

// Transmit configuration register
#define TCR_VERSION     0x7CC00000
#define TCR_IFG1        0x2000000
#define TCR_IFG0        0x1000000
#define TCR_MXDMA1      0x200

// Receive configuration register
#define RCR_RBLEN0      0x800 // (just this one: a 16 KB buffer)
#define RCR_MXDMA2      0x400
#define RCR_MXDMA1      0x200
#define RCR_AB          0x08 // broadcasts
#define RCR_APM         0x02 // those for our MAC

// Transmit status of descriptor 0-3
#define TSD_TABT        0x40000000
#define TSD_OWC         0x20000000
#define TSD_EARLY       0x80000 // start sending once it has 256 bytes
#define TSD_TOK         0x8000
#define TSD_TUN         0x4000

// Interrupt status (and mask) register
#define ISR_SERR        0x8000
#define ISR_TIMEOUT     0x4000
#define ISR_FIFOOVW     0x40
#define ISR_PUN         0x20
#define ISR_RXOVW       0x10
#define ISR_TER         0x08
#define ISR_TOK         0x04
#define ISR_RER         0x02
#define ISR_ROK         0x01

// What's before each packet in the receive buffer
struct rtl_packet_header {
	u16 ROK : 1;
	u16 FAE : 1;
	u16 CRC : 1;
	u16 LONG : 1;
	u16 RUNT : 1;
	u16 ISE : 1;
	u16 reserved : 7;
	u16 BAR : 1;
	u16 PAM : 1;
	u16 MAR : 1;
	u16 plength; // (its CRC's part of it)
};

#define RTL_TX_BUFFERS 4
#define RTL_TX_SIZE 1792 // the longest that it can send
#define RTL_WAITING 64 // how many can wait for one of those buffers
#define RTL_RX_SIZE 0x4000

// A packet that's waiting to be sent
struct rtl_waiting {
	size_t length;
	u8 data[RTL_TX_SIZE];
};

struct rtl8139_buf {
	u8 *addr;
	u32 paddr; // where the card finds it
};

struct rtl_details {
	u32 id; // what devmgr calls this device
	bool ready; // is it working yet ?
	u32 net_id; // what net calls it (0: net doesn't know about it yet)
	pthread_mutex_t lock; // (its interrupts have a thread, and packets to send don't come from that)
	u16 iobase;
	u8 irq;
	u8 mac[6];
	struct rtl8139_buf tx[RTL_TX_BUFFERS];
	struct rtl8139_buf rx;
	size_t rx_offset; // where the next packet will be
	union { // the last one
		net_data packet;
		u8 space[sizeof(net_data) + NET_MAX_PACKET];
	} received;
	// How many packets have been queued, and how many of those are done
	unsigned tx_queue, tx_complete;
	// The ones that it hasn't got yet, from wait_first to wait_next
	struct rtl_waiting waiting[RTL_WAITING];
	unsigned wait_first, wait_next;
};

// Start one. (iobase and irq have to be set)
bool init_rtl8139(struct rtl_details *rd);

// It got a packet (this is in main.c)
void rtl_new_packet(struct rtl_details *rd, net_data *packet);

// Queue a packet to be sent. false: there isn't room for it
bool rtl_send_packet(struct rtl_details *rd, const void *packet, size_t length);

// Deal with everything that the card wants us to
void rtl_inthandler(struct rtl_details *rd);

#endif
