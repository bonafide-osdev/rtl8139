//              ---- rtl8139.c ----
// this source code (making up part of the rtl8139 driver)
// is copyright 2006-2007 Scott Parlane, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "sys/os.h"
#include "string.h"
#include "extra/diag.h"
#include "extra/io.h"
#include "devmgr/devmgr.h"

#include "rtl8139.h"

#define MIN_PACKET 60 // (without the CRC, which the card adds)

// Which packets has it finished with ?
static void rtl_sent(struct rtl_details *rd){
	while(rd->tx_complete != rd->tx_queue){
		u32 status = inportl(rd->iobase + TSD0 + (rd->tx_complete % RTL_TX_BUFFERS) * 4);
		if(!(status & (TSD_TOK | TSD_TUN | TSD_TABT))){
			break; // (it's still sending this one)
		}
		if(!(status & TSD_TOK)){
			printf("RTL: couldn't send a packet (0x%x)\n", (unsigned)status);
		}
		rd->tx_complete++;
	}
}

static bool is_full(const struct rtl_details *rd){
	return rd->tx_queue - rd->tx_complete >= RTL_TX_BUFFERS;
}

// Give it a packet. (It isn't full)
static void start_sending(struct rtl_details *rd, const void *packet, size_t length){
	const unsigned n = rd->tx_queue % RTL_TX_BUFFERS;
	memcpy(rd->tx[n].addr, packet, length);
	if(length < MIN_PACKET){
		memset(rd->tx[n].addr + length, 0, MIN_PACKET - length);
		length = MIN_PACKET;
	}
	rd->tx_queue++;
	outportl(rd->iobase + TSD0 + n * 4, length | TSD_EARLY); // (this starts it)
}

// Send as many as it can take of those that are waiting
static void send_waiting(struct rtl_details *rd){
	rtl_sent(rd);
	while(rd->wait_first != rd->wait_next && !is_full(rd)){
		const struct rtl_waiting *w = &rd->waiting[rd->wait_first % RTL_WAITING];
		start_sending(rd, w->data, w->length);
		rd->wait_first++;
	}
}

static bool queue_packet(struct rtl_details *rd, const void *packet, size_t length){
	if(length > RTL_TX_SIZE){
		printf("RTL: packet is longer than %u bytes\n", RTL_TX_SIZE);
		return false;
	}
	send_waiting(rd); // (its interrupt could be on the way)
	if(rd->wait_first == rd->wait_next && !is_full(rd)){
		start_sending(rd, packet, length);
		return true;
	}
	// (it only has a few buffers, and TCP sends a lot at once)
	if(rd->wait_next - rd->wait_first >= RTL_WAITING){
		printf("RTL: too many packets at once\n");
		return false;
	}
	struct rtl_waiting *w = &rd->waiting[rd->wait_next++ % RTL_WAITING];
	w->length = length;
	memcpy(w->data, packet, length);
	return true;
}

bool rtl_send_packet(struct rtl_details *rd, const void *packet, size_t length){
	pthread_mutex_lock(&rd->lock);
	bool queued = queue_packet(rd, packet, length);
	pthread_mutex_unlock(&rd->lock);
	return queued;
}

static bool rtl_packet_ok(const struct rtl_packet_header *header){
	return header->ROK && !header->RUNT && !header->LONG && !header->CRC
		&& header->plength >= MIN_PACKET + 4 && header->plength <= 1600;
}

// Set the card up, from a reset. What it was sending, or had received, is lost
static bool init_rtl8139_hard(struct rtl_details *rd){
	outportb(rd->iobase + CR, CR_RST);
	int tries = 10000;
	while(inportb(rd->iobase + CR) & CR_RST){
		if(--tries == 0){
			return false;
		}
	}
	rd->rx_offset = 0;
	rd->tx_queue = 0;
	rd->tx_complete = 0;

	outportb(rd->iobase + CR9346, CR9346_UNLOCK);
	outportb(rd->iobase + CONFIG1, 0); // (it's not asleep)
	outportb(rd->iobase + CONFIG1, (inportb(rd->iobase + CONFIG1) & ~CONFIG1_LEDS) | CONFIG1_DVRLOAD);
	outportb(rd->iobase + CONFIG4, inportb(rd->iobase + CONFIG4) | CONFIG4_FIFO);
	outportb(rd->iobase + CR9346, CR9346_LOCK);

	outportl(rd->iobase + RBSTART, rd->rx.paddr);
	for(int i = 0; i < RTL_TX_BUFFERS; i++){
		outportl(rd->iobase + TSAD0 + i * 4, rd->tx[i].paddr);
	}
	outportl(rd->iobase + RXMISS, 0);
	outportw(rd->iobase + MULINT, 0);

	// (these two can only be set once it's on)
	outportb(rd->iobase + CR, CR_TE | CR_RE);
	outportl(rd->iobase + TCR, TCR_IFG1 | TCR_IFG0 | TCR_MXDMA1);
	outportl(rd->iobase + RCR, RCR_RBLEN0 | RCR_MXDMA2 | RCR_MXDMA1 | RCR_AB | RCR_APM);
	outportl(rd->iobase + MAR0, 0);
	outportl(rd->iobase + MAR0 + 4, 0);

	outportw(rd->iobase + IMR, ISR_SERR | ISR_TIMEOUT | ISR_FIFOOVW | ISR_PUN | ISR_RXOVW
		| ISR_TER | ISR_TOK | ISR_RER | ISR_ROK);
	return true;
}

// Copy from the receive buffer. What doesn't fit before its end is at its start
static void copy_received(const struct rtl_details *rd, void *to, size_t offset, size_t length){
	offset %= RTL_RX_SIZE;
	size_t first = (length < RTL_RX_SIZE - offset) ? length : RTL_RX_SIZE - offset;
	memcpy(to, rd->rx.addr + offset, first);
	memcpy((u8 *)to + first, rd->rx.addr, length - first);
}

static void rtl_received(struct rtl_details *rd){
	while(!(inportb(rd->iobase + CR) & CR_BUFE)){
		struct rtl_packet_header header;
		memcpy(&header, rd->rx.addr + rd->rx_offset, sizeof(header));
		if(!rtl_packet_ok(&header)){
			// There's no telling where the next one is
			printf("RTL: bad data from the card, resetting it\n");
			if(!init_rtl8139_hard(rd)){
				printf("RTL: FAILURE resetting it\n");
			}
			return;
		}
		// NEW PACKET, tell higher level. It's after the header
		size_t length = header.plength - 4; // (without the CRC)
		if(rd->net_id != 0 && length <= NET_MAX_PACKET){
			net_data *packet = &rd->received.packet;
			copy_received(rd, packet->data, rd->rx_offset + sizeof(header), length);
			packet->length = length;
			rtl_new_packet(rd, packet);
		}
		length = sizeof(header) + header.plength;
		// (the next is on a multiple of 4)
		rd->rx_offset = ((rd->rx_offset + length + 3) & ~(size_t)3) % RTL_RX_SIZE;
		outportw(rd->iobase + CAPR, rd->rx_offset - 0x10);
	}
}

void rtl_inthandler(struct rtl_details *rd){
	u16 isr;
	pthread_mutex_lock(&rd->lock);
	while((isr = inportw(rd->iobase + ISR)) != 0){
		// (first, so that there's another interrupt for what comes after this)
		outportw(rd->iobase + ISR, isr);
		if(isr & (ISR_ROK | ISR_RER | ISR_RXOVW | ISR_FIFOOVW)){
			rtl_received(rd);
		}
		send_waiting(rd);
	}
	pthread_mutex_unlock(&rd->lock);
}

#define DMA_SIZE 0x10000

// Get the memory that it shares with the card: a page for each of the transmit
// buffers, and then the receive buffer
static bool init_rtl8139_soft(struct rtl_details *rd){
	u8 *v = NULL;
	u32 p;
	for(p = 0x10000; p + DMA_SIZE < 0xA0000; p += DMA_SIZE){
		v = palloc(p, DMA_SIZE);
		if(v != NULL){
			break;
		}
	}
	if(v == NULL){
		return false;
	}
	for(int i = 0; i < RTL_TX_BUFFERS; i++){
		rd->tx[i] = (struct rtl8139_buf){ v + i * 4096, p + i * 4096 };
	}
	rd->rx = (struct rtl8139_buf){ v + RTL_TX_BUFFERS * 4096, p + RTL_TX_BUFFERS * 4096 };
	return true;
}

static const char *rtl_type(u32 tcr){
	switch(tcr & TCR_VERSION){
		case 0x74000000: return "8139C";
		case 0x74400000: return "8139D";
		case 0x74800000: return "8139C+";
		case 0x74C00000: return "8101L";
		default: return "8139 (not sure which)";
	}
}

bool init_rtl8139(struct rtl_details *rd){
	printf("RTL: iobase = 0x%x, irq = %u\n", rd->iobase, rd->irq);
	if(pthread_mutex_init(&rd->lock, NULL) != 0){
		printf("RTL: FAILURE making a lock\n");
		return false;
	}
	u32 tcr = inportl(rd->iobase + TCR);
	if(tcr == 0xFFFFFFFF){
		printf("RTL: FAILURE, the card isn't there\n");
		return false;
	}
	if(!init_rtl8139_soft(rd)){
		printf("RTL: FAILURE getting memory for the card\n");
		return false;
	}
	if(!init_rtl8139_hard(rd)){
		printf("RTL: FAILURE resetting the card\n");
		return false;
	}
	devmgr_dev_was_reset(rd->id);
	for(int i = 0; i < 6; i++){
		rd->mac[i] = inportb(rd->iobase + IDR0 + i);
	}
	printf("RTL: it's an RTL%s, and its MAC is %02x:%02x:%02x:%02x:%02x:%02x\n", rtl_type(tcr),
		rd->mac[0], rd->mac[1], rd->mac[2], rd->mac[3], rd->mac[4], rd->mac[5]);
	return true;
}
