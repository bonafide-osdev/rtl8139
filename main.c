//              ---- main.c ----
// this source code (making up part of the rtl8139 driver)
// is copyright 2006-2007 ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#include "sys/os.h"
#include "extra/diag.h"
#include "devmgr/devmgr.h"

#include "rtl8139.h"

// Any of the packets that devmgr sends
union packet {
	devmgr_packet header;
	devmgr_add_driver driver;
	devmgr_driver_find_device device;
};

// The header of a packet of this type, for data like this
#define HEADER(TYPE, DATA) { TYPE, sizeof(DATA) - sizeof(devmgr_packet) }

static cap_id devmgr;
static u32 driver_id; // devmgr's for us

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
			// (it needs to know where it is, to do more)
			printf("RTL: Added a new RTL nic (%u)\n", p.device.Did);
		}else{
			printf("RTL: not handling 0x%x atm\n", s < sizeof(p.header) ? 0 : p.header.type);
		}
	}
}
