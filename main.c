//              ---- main.c ----
// this source code (making up part of the rtl8139 driver)
// is copyright 2006-2007 ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "sys/os.h"
#include "stdlib.h"
#include "extra/threads.h"
#include "extra/diag.h"
#include "devmgr/devmgr.h"

#include "rtl8139.h"

// Any of the packets that devmgr sends
union packet {
	devmgr_packet header;
	devmgr_add_driver driver;
	devmgr_driver_find_device device;
	devmgr_device_get_info info;
};

// The header of a packet of this type, for data like this
#define HEADER(TYPE, DATA) { TYPE, sizeof(DATA) - sizeof(devmgr_packet) }

static cap_id devmgr;
static u32 driver_id; // devmgr's for us

static struct rtl_details **nics;
static size_t rtl_count = 0;

static struct rtl_details *add_nic(u32 id){
	struct rtl_details **t = realloc(nics, sizeof(struct rtl_details *) * (rtl_count + 1));
	if(t == NULL){
		return NULL;
	}
	nics = t;
	struct rtl_details *nn = calloc(1, sizeof(struct rtl_details));
	if(nn != NULL){
		nn->id = id;
		nics[rtl_count++] = nn;
	}
	return nn;
}

static struct rtl_details *find_nic(u32 id){
	for(size_t i = 0; i < rtl_count; i++){
		if(nics[i]->id == id){
			return nics[i];
		}
	}
	return NULL;
}

// Tell devmgr what we are
static bool set_info(void){
	devmgr_driver_set_info ddsi = {
		.header = HEADER(DEVMGR_DRIVER_SET_INFO, ddsi),
		.id = { driver_id },
		.subclass = true,
		.classname = "Networking",
		.subclassname = "Ethernet",
		.name = "RTL8139",
	};
	return ipc_reply(devmgr, &ddsi, sizeof(ddsi), NULL, 0);
}

// Tell devmgr which devices we can handle
static bool find_devices(void){
	devmgr_driver_find_device ddfd = {
		.header = HEADER(DEVMGR_DRIVER_FIND_DEVICE, ddfd),
		.id = { driver_id },
		.vend = RTL_VENDOR,
		.dev = RTL_DEVICE,
	};
	return ipc_reply(devmgr, &ddfd, sizeof(ddfd), NULL, 0);
}

// Ask devmgr something about a device
static void get_info(const struct rtl_details *nn, devmgr_info_type what){
	devmgr_device_get_info ddgi = {
		.header = HEADER(DEVMGR_DEVICE_GET_INFO, ddgi),
		.id = { driver_id },
		.Did = nn->id,
		.dit = what,
	};
	if(!ipc_reply(devmgr, &ddgi, sizeof(ddgi), NULL, 0)){
		printf("RTL: FAILURE asking devmgr about it\n");
	}
}

#define THREAD_STACK 0x4000

// Each one's interrupts have a thread
static void interrupts(void *param){
	struct rtl_details *nn = param;
	while(wait_irq(nn->irq)){
		rtl_inthandler(nn);
	}
	printf("RTL: FAILURE, can't wait for IRQ %u\n", nn->irq);
}

// devmgr has found us a device
static void device_found(const devmgr_driver_find_device *ddfd){
	struct rtl_details *nn = add_nic(ddfd->Did);
	if(nn == NULL){
		printf("RTL: no memory\n");
		return;
	}
	printf("RTL: Added a new RTL nic (%u)\n", nn->id);
	get_info(nn, devmgr_io); // (and its irq after that)
}

// devmgr has told us something about one
static void got_info(const devmgr_device_get_info *ddgi){
	struct rtl_details *nn = find_nic(ddgi->Did);
	if(nn == NULL){
		printf("RTL: something is wrong, i dont know about device %u\n", ddgi->Did);
		return;
	}
	if(ddgi->dit == devmgr_io && nn->iobase == 0 && ddgi->info.start != 0){
		nn->iobase = ddgi->info.start;
		get_info(nn, devmgr_irq);
	}else if(ddgi->dit == devmgr_irq && nn->iobase != 0 && nn->irq == 0 && ddgi->info.start != 0){
		nn->irq = ddgi->info.start;
		if(init_rtl8139(nn) && create_thread(interrupts, nn, THREAD_STACK).id == 0){
			printf("RTL: FAILURE starting a thread\n");
		}
	}else{
		printf("RTL: not sure what to do with %u\n", ddgi->dit);
	}
}

int main(void){
	union packet p;
	size_t s;
	set_description("RTL");
	// devmgr's the first to say something (it's what loader told it about us)
	do{
		devmgr.id = CAP_ALL;
		s = ipc_recv(&devmgr, &p, sizeof(p), NULL, 0, true);
	}while(s != sizeof(p.driver) || p.header.type != DEVMGR_ADD_DRIVER);
	driver_id = p.driver.id;
	printf("RTL: started (driver id = %u)\n", driver_id);
	if(!set_info() || !find_devices()){
		printf("RTL: FAILURE telling devmgr about us\n");
		return 1;
	}
	while(1){
		cap_id from = devmgr;
		s = ipc_recv(&from, &p, sizeof(p), NULL, 0, true);
		if(s == 0){
			continue; // (it doesn't wait yet)
		}
		if(s == sizeof(p.device) && p.header.type == DEVMGR_DRIVER_FIND_DEVICE){
			device_found(&p.device);
		}else if(s == sizeof(p.info) && p.header.type == DEVMGR_DEVICE_GET_INFO){
			got_info(&p.info);
		}else{
			printf("RTL: not handling 0x%x atm\n", s < sizeof(p.header) ? 0 : p.header.type);
		}
	}
}
