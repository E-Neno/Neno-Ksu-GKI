// SPDX-License-Identifier: GPL-2.0

#ifndef MEMBRIDGE_PROTOCOL_H
#define MEMBRIDGE_PROTOCOL_H

#include <stdint.h>

#define MEMBRIDGE_MAGIC              0x4d425231U /* "MBR1" */
#define MEMBRIDGE_PROTOCOL_VERSION   1U
#define MEMBRIDGE_HEADER_SIZE        20U
#define MEMBRIDGE_MAX_PAYLOAD        (64U * 1024U)
#define MEMBRIDGE_TOKEN_SIZE         32U
#define MEMBRIDGE_DEFAULT_PORT       27183U
#define MEMBRIDGE_MAX_BATCH          128U
#define MEMBRIDGE_MAX_READ_SIZE      256U

enum membridge_command {
	MEMBRIDGE_CMD_AUTH = 1,
	MEMBRIDGE_CMD_PING = 2,
	MEMBRIDGE_CMD_INFO = 3,
	MEMBRIDGE_CMD_BATCH_READ = 4,
};

enum membridge_capability {
	MEMBRIDGE_CAP_BATCH_IOCTL = 1U << 0,
	MEMBRIDGE_CAP_LOCAL_ONLY = 1U << 1,
	MEMBRIDGE_CAP_PRIVILEGE_SPLIT = 1U << 2,
	MEMBRIDGE_CAP_SESSION_GATE = 1U << 3,
	MEMBRIDGE_CAP_UNIX_UPSTREAM = 1U << 4,
};

static inline uint16_t membridge_load_be16(const uint8_t *p)
{
	return ((uint16_t)p[0] << 8) | p[1];
}

static inline uint32_t membridge_load_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static inline uint64_t membridge_load_be64(const uint8_t *p)
{
	return ((uint64_t)membridge_load_be32(p) << 32) |
	       membridge_load_be32(p + 4);
}

static inline void membridge_store_be16(uint8_t *p, uint16_t value)
{
	p[0] = (uint8_t)(value >> 8);
	p[1] = (uint8_t)value;
}

static inline void membridge_store_be32(uint8_t *p, uint32_t value)
{
	p[0] = (uint8_t)(value >> 24);
	p[1] = (uint8_t)(value >> 16);
	p[2] = (uint8_t)(value >> 8);
	p[3] = (uint8_t)value;
}

static inline void membridge_store_be64(uint8_t *p, uint64_t value)
{
	membridge_store_be32(p, (uint32_t)(value >> 32));
	membridge_store_be32(p + 4, (uint32_t)value);
}

#endif
