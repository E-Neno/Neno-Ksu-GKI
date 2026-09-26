/* SPDX-License-Identifier: GPL-2.0+ WITH Linux-syscall-note */
#ifndef UHIDBRIDGE_LINUX_UHID_H
#define UHIDBRIDGE_LINUX_UHID_H

#include <stdint.h>
#include <linux/input.h>

#ifndef HID_MAX_DESCRIPTOR_SIZE
#define HID_MAX_DESCRIPTOR_SIZE 4096
#endif

enum uhid_event_type {
	__UHID_LEGACY_CREATE,
	UHID_DESTROY,
	UHID_START,
	UHID_STOP,
	UHID_OPEN,
	UHID_CLOSE,
	UHID_OUTPUT,
	__UHID_LEGACY_OUTPUT_EV,
	__UHID_LEGACY_INPUT,
	UHID_GET_REPORT,
	UHID_GET_REPORT_REPLY,
	UHID_CREATE2,
	UHID_INPUT2,
	UHID_SET_REPORT,
	UHID_SET_REPORT_REPLY,
};

struct uhid_create2_req {
	uint8_t name[128];
	uint8_t phys[64];
	uint8_t uniq[64];
	uint16_t rd_size;
	uint16_t bus;
	uint32_t vendor;
	uint32_t product;
	uint32_t version;
	uint32_t country;
	uint8_t rd_data[HID_MAX_DESCRIPTOR_SIZE];
} __attribute__((packed));

#define UHID_DATA_MAX 4096

struct uhid_input2_req {
	uint16_t size;
	uint8_t data[UHID_DATA_MAX];
} __attribute__((packed));

struct uhid_event {
	uint32_t type;
	union {
		struct uhid_create2_req create2;
		struct uhid_input2_req input2;
	} u;
} __attribute__((packed));

#endif
