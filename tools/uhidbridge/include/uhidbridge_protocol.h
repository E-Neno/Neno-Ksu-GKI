/* SPDX-License-Identifier: GPL-2.0+ WITH Linux-syscall-note */
#ifndef UHIDBRIDGE_PROTOCOL_H
#define UHIDBRIDGE_PROTOCOL_H

#include <stdint.h>

#define UHIDBRIDGE_MAGIC "UHB1"
#define UHIDBRIDGE_VERSION 1U
#define UHIDBRIDGE_HEADER_SIZE 20U
#define UHIDBRIDGE_MAX_PAYLOAD 4096U
#define UHIDBRIDGE_INFO_SIZE 80U
#define UHIDBRIDGE_TOUCH_SIZE 8U

enum uhidbridge_command {
	UHIDBRIDGE_CMD_AUTH = 1, /* Reserved for a future local token layer. */
	UHIDBRIDGE_CMD_INFO = 2,
	UHIDBRIDGE_CMD_CREATE = 3,
	UHIDBRIDGE_CMD_TOUCH = 4,
	UHIDBRIDGE_CMD_DESTROY = 5,
};

enum uhidbridge_touch_action {
	UHIDBRIDGE_TOUCH_DOWN = 1,
	UHIDBRIDGE_TOUCH_MOVE = 2,
	UHIDBRIDGE_TOUCH_UP = 3,
};

static inline uint16_t uhidbridge_load_be16(const uint8_t *p)
{
	return ((uint16_t)p[0] << 8) | p[1];
}

static inline void uhidbridge_store_be16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static inline uint32_t uhidbridge_load_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static inline void uhidbridge_store_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

#endif
