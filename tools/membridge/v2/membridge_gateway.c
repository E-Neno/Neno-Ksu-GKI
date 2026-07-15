// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include "membridge_v2_common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define MEMBRIDGE_IDLE_TIMEOUT_SEC 30

struct gateway_config {
	const char *socket_path;
	pid_t worker_pid;
	uid_t gateway_uid;
	int control_fd;
	int allow_unconfined_test;
};

static void usage(const char *program)
{
	fprintf(stderr,
#ifdef MEMBRIDGE_V2_TESTING
		"Usage: %s --control-fd FD --worker-pid PID --gateway-uid UID "
		"--unix-socket PATH"
		" [--test-allow-unconfined]"
		"\n",
#else
		"Usage: %s --control-fd FD --worker-pid PID\n",
#endif
		program);
}

#ifdef MEMBRIDGE_V2_TESTING
static int path_is_normalized_absolute(const char *path)
{
	size_t length;

	if (!path || path[0] != '/')
		return 0;
	length = strlen(path);
	if (length < 2 || length >= sizeof(((struct sockaddr_un *)0)->sun_path) ||
	    path[length - 1] == '/' || strstr(path, "//") ||
	    strstr(path, "/./") || strstr(path, "/../") ||
	    !strcmp(path + length - 2, "/.") ||
	    (length >= 3 && !strcmp(path + length - 3, "/..")))
		return 0;
	return 1;
}
#endif

static int parse_arguments(int argc, char **argv, struct gateway_config *config)
{
	int saw_control = 0;
	int saw_pid = 0;
#ifdef MEMBRIDGE_V2_TESTING
	int saw_uid = 0;
#endif
	int index;

	memset(config, 0, sizeof(*config));
	config->control_fd = -1;
#ifndef MEMBRIDGE_V2_TESTING
	config->gateway_uid = (uid_t)MEMBRIDGE_V2_GATEWAY_UID;
	config->socket_path = MEMBRIDGE_V2_INIT_SOCKET_PATH;
#endif
	for (index = 1; index < argc; index++) {
		if (!strcmp(argv[index], "--control-fd") && index + 1 < argc) {
			if (saw_control || membridge_v2_parse_fd(
						   argv[++index], &config->control_fd))
				return -1;
			saw_control = 1;
		} else if (!strcmp(argv[index], "--worker-pid") &&
			   index + 1 < argc) {
			if (saw_pid || membridge_v2_parse_pid(
					       argv[++index], &config->worker_pid))
				return -1;
			saw_pid = 1;
#ifdef MEMBRIDGE_V2_TESTING
		} else if (!strcmp(argv[index], "--gateway-uid") &&
			   index + 1 < argc) {
			if (saw_uid || membridge_v2_parse_uid(
					       argv[++index], &config->gateway_uid))
				return -1;
			saw_uid = 1;
		} else if (!strcmp(argv[index], "--unix-socket") &&
			   index + 1 < argc) {
			if (config->socket_path)
				return -1;
			config->socket_path = argv[++index];
		} else if (!strcmp(argv[index], "--test-allow-unconfined")) {
			config->allow_unconfined_test = 1;
#endif /* MEMBRIDGE_V2_TESTING */
		} else {
			return -1;
		}
	}
	if (!saw_control || !saw_pid || config->worker_pid == getpid())
		return -1;
#ifdef MEMBRIDGE_V2_TESTING
	if (!saw_uid || !config->socket_path ||
	    !path_is_normalized_absolute(config->socket_path))
		return -1;
	if (membridge_v2_validate_trusted_path(config->socket_path))
		return -1;
#endif
	return 0;
}

static int verify_gateway_fd_state(int control_fd)
{
	const int allowed_fds[] = {
		STDIN_FILENO,
		STDOUT_FILENO,
		STDERR_FILENO,
		control_fd,
	};
	int ret = membridge_v2_verify_null_stdio(1);

	if (!ret)
		ret = membridge_v2_verify_only_fds(
			allowed_fds, sizeof(allowed_fds) / sizeof(allowed_fds[0]));
	return ret;
}

static int validate_worker_control(const struct gateway_config *config)
{
	struct membridge_v2_peer_cred credentials;
	int ret;

	ret = membridge_v2_set_cloexec(config->control_fd, 1);
	if (!ret)
		ret = membridge_v2_enable_passcred(config->control_fd);
	if (!ret)
		ret = membridge_v2_validate_seqpacket_fd(config->control_fd);
	if (!ret)
		ret = membridge_v2_get_peer_credentials(config->control_fd,
						    &credentials);
	if (!ret && !membridge_v2_peer_matches(
			    &credentials, config->worker_pid, 0, 0))
		ret = -EACCES;
	if (!ret)
		ret = membridge_v2_harden_null_stdio();
	if (!ret)
		ret = verify_gateway_fd_state(config->control_fd);
	return ret;
}

static int configure_client_socket(int fd)
{
	struct timeval timeout = {
		.tv_sec = MEMBRIDGE_IDLE_TIMEOUT_SEC,
		.tv_usec = 0,
	};

	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
		       sizeof(timeout)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
		       sizeof(timeout)) < 0)
		return -errno;
	return 0;
}

static int validate_proxy_peer(int fd, uid_t proxy_uid)
{
	struct ucred credentials;
	socklen_t size = sizeof(credentials);

	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) < 0)
		return -errno;
	if (size != sizeof(credentials) || credentials.pid <= 0 ||
	    credentials.uid != proxy_uid || credentials.gid != proxy_uid)
		return -EACCES;
	return 0;
}

static void encode_response_header(uint8_t header[MEMBRIDGE_HEADER_SIZE],
				   uint16_t command, uint32_t request_id,
				   uint32_t payload_size, int32_t status)
{
	membridge_store_be32(header, MEMBRIDGE_MAGIC);
	membridge_store_be16(header + 4, MEMBRIDGE_PROTOCOL_VERSION);
	membridge_store_be16(header + 6, command);
	membridge_store_be32(header + 8, request_id);
	membridge_store_be32(header + 12, payload_size);
	membridge_store_be32(header + 16, (uint32_t)status);
}

static int send_response(int fd, uint16_t command, uint32_t request_id,
			 int32_t status, const void *payload, uint32_t payload_size)
{
	uint8_t header[MEMBRIDGE_HEADER_SIZE];
	int ret;

	encode_response_header(header, command, request_id, payload_size, status);
	ret = membridge_v2_write_stream(fd, header, sizeof(header));
	if (!ret && payload_size)
		ret = membridge_v2_write_stream(fd, payload, payload_size);
	return ret;
}

static int receive_request(int fd, uint16_t *command, uint32_t *request_id,
			   uint8_t *payload, uint32_t *payload_size)
{
	uint8_t header[MEMBRIDGE_HEADER_SIZE];
	uint32_t size;
	int ret;

	ret = membridge_v2_read_stream_exact(fd, header, sizeof(header));
	if (ret != 1)
		return ret;
	if (membridge_load_be32(header) != MEMBRIDGE_MAGIC ||
	    membridge_load_be16(header + 4) != MEMBRIDGE_PROTOCOL_VERSION ||
	    membridge_load_be32(header + 16))
		return -EPROTO;
	size = membridge_load_be32(header + 12);
	if (size > MEMBRIDGE_MAX_PAYLOAD)
		return -EMSGSIZE;
	*command = membridge_load_be16(header + 6);
	*request_id = membridge_load_be32(header + 8);
	*payload_size = size;
	if (!size)
		return 1;
	return membridge_v2_read_stream_exact(fd, payload, size);
}

static int validate_batch_request(const uint8_t *payload, size_t size,
				  uint16_t *count)
{
	uint16_t item_count;
	uint16_t index;
	size_t expected;

	if (!payload || !count || size < MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE)
		return -EINVAL;
	item_count = membridge_load_be16(payload + 4);
	if (!membridge_load_be32(payload) ||
	    membridge_load_be32(payload) > INT32_MAX || !item_count ||
	    item_count > MEMBRIDGE_MAX_BATCH || membridge_load_be16(payload + 6))
		return -EINVAL;
	expected = MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE +
		   (size_t)item_count * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE;
	if (size != expected)
		return -EINVAL;
	for (index = 0; index < item_count; index++) {
		const uint8_t *item = payload +
			MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE +
			(size_t)index * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE;
		uint64_t address = membridge_load_be64(item);
		uint16_t read_size = membridge_load_be16(item + 8);

		if (!read_size || read_size > MEMBRIDGE_MAX_READ_SIZE ||
		    membridge_load_be16(item + 10) ||
		    address > UINT64_MAX - read_size)
			return -EINVAL;
	}
	*count = item_count;
	return 0;
}

static int validate_batch_response(const uint8_t *payload, size_t size,
				   const uint8_t *request_payload,
				   uint16_t expected_count)
{
	uint16_t count;
	uint16_t index;
	size_t offset;

	if (!payload || size < MEMBRIDGE_V2_BATCH_RESPONSE_BASE_SIZE ||
	    membridge_load_be16(payload + 2))
		return -EPROTO;
	count = membridge_load_be16(payload);
	if (!count || count != expected_count || count > MEMBRIDGE_MAX_BATCH)
		return -EPROTO;
	offset = MEMBRIDGE_V2_BATCH_RESPONSE_BASE_SIZE;
	for (index = 0; index < count; index++) {
		int32_t item_status;
		uint16_t data_size;
		uint16_t requested_size;

		if (offset + MEMBRIDGE_V2_BATCH_RESPONSE_ITEM_SIZE > size)
			return -EPROTO;
		item_status = (int32_t)membridge_load_be32(payload + offset);
		data_size = membridge_load_be16(payload + offset + 4);
		requested_size = membridge_load_be16(
			request_payload + MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE +
			(size_t)index * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE + 8);
		if (membridge_load_be16(payload + offset + 6) ||
		    data_size > requested_size || data_size > MEMBRIDGE_MAX_READ_SIZE ||
		    item_status < -MEMBRIDGE_V2_MAX_ERRNO ||
		    (item_status < 0 && data_size) ||
		    (item_status >= 0 && item_status != data_size))
			return -EPROTO;
		offset += MEMBRIDGE_V2_BATCH_RESPONSE_ITEM_SIZE;
		if (offset + data_size > size)
			return -EPROTO;
		offset += data_size;
	}
	return offset == size ? 0 : -EPROTO;
}

static uint32_t next_internal_request_id(void)
{
	static uint32_t request_id;

	request_id++;
	if (!request_id)
		request_id++;
	return request_id;
}

static int request_worker(int control_fd, pid_t worker_pid,
			  const uint8_t *request_payload,
			  uint32_t request_size, uint16_t expected_count,
			  uint8_t *response_payload, uint32_t *response_size,
			  int32_t *operation_status)
{
	uint8_t request[MEMBRIDGE_V2_RUNTIME_REQUEST_MAX_SIZE];
	uint8_t response[MEMBRIDGE_V2_RUNTIME_RESPONSE_MAX_SIZE];
	struct membridge_v2_peer_cred credentials;
	struct membridge_v2_runtime_header header;
	uint32_t internal_id = next_internal_request_id();
	ssize_t read_size;
	int result;

	*operation_status = 0;
	membridge_v2_encode_runtime_header(
		request, MEMBRIDGE_V2_BATCH_REQUEST, internal_id, request_size, 0);
	memcpy(request + MEMBRIDGE_V2_RUNTIME_HEADER_SIZE, request_payload,
	       request_size);
	result = membridge_v2_send_packet(
		control_fd, request, MEMBRIDGE_V2_RUNTIME_HEADER_SIZE + request_size);
	membridge_v2_wipe(request, sizeof(request));
	if (result)
		goto out;
	read_size = membridge_v2_recv_packet(
		control_fd, response, sizeof(response),
		MEMBRIDGE_V2_CONTROL_TIMEOUT_MS, &credentials);
	if (read_size < 0) {
		result = (int)read_size;
		goto out;
	}
	if (!membridge_v2_peer_matches(&credentials, worker_pid, 0, 0)) {
		result = -EACCES;
		goto out;
	}
	result = membridge_v2_decode_runtime_header(
		response, (size_t)read_size, MEMBRIDGE_V2_BATCH_RESPONSE, &header);
	if (result)
		goto out;
	if (header.request_id != internal_id) {
		result = -EPROTO;
		goto out;
	}
	if (header.status) {
		*operation_status = header.status;
		result = 0;
		goto out;
	}
	result = validate_batch_response(
		response + MEMBRIDGE_V2_RUNTIME_HEADER_SIZE, header.payload_size,
		request_payload, expected_count);
	if (result)
		goto out;
	memcpy(response_payload,
	       response + MEMBRIDGE_V2_RUNTIME_HEADER_SIZE, header.payload_size);
	*response_size = header.payload_size;
out:
	membridge_v2_wipe(request, sizeof(request));
	membridge_v2_wipe(response, sizeof(response));
	return result;
}

static int handle_client(int client_fd, int control_fd,
			 const struct membridge_v2_bootstrap *bootstrap,
			 int *control_fatal)
{
	uint8_t *payload;
	uint8_t *response;
	int authenticated = 0;
	int result = 0;

	*control_fatal = 0;
	payload = calloc(1, MEMBRIDGE_MAX_PAYLOAD);
	response = calloc(1, MEMBRIDGE_MAX_PAYLOAD);
	if (!payload || !response) {
		result = -ENOMEM;
		goto out;
	}
	while (!membridge_v2_stop_requested) {
		uint32_t payload_size = 0;
		uint32_t request_id = 0;
		uint32_t response_size = 0;
		uint16_t command = 0;
		int32_t status = 0;
		int ret;

		ret = receive_request(client_fd, &command, &request_id, payload,
				      &payload_size);
		if (!ret)
			break;
		if (ret < 0) {
			result = ret;
			break;
		}
		if (!authenticated) {
			if (command != MEMBRIDGE_CMD_AUTH ||
			    payload_size != MEMBRIDGE_TOKEN_SIZE ||
			    !membridge_v2_constant_time_equal(
				    payload, bootstrap->token, MEMBRIDGE_TOKEN_SIZE)) {
				(void)send_response(client_fd, command, request_id,
						    -EACCES, NULL, 0);
				result = -EACCES;
				break;
			}
			authenticated = 1;
			ret = send_response(client_fd, command, request_id, 0,
					    NULL, 0);
			membridge_v2_wipe(payload, payload_size);
			if (ret) {
				result = ret;
				break;
			}
			continue;
		}
		switch (command) {
		case MEMBRIDGE_CMD_AUTH:
			status = -EALREADY;
			break;
		case MEMBRIDGE_CMD_PING:
			if (payload_size > 64)
				status = -EMSGSIZE;
			else {
				memcpy(response, payload, payload_size);
				response_size = payload_size;
			}
			break;
		case MEMBRIDGE_CMD_INFO:
			if (payload_size) {
				status = -EINVAL;
				break;
			}
			membridge_store_be16(response, 2);
			membridge_store_be16(response + 2,
					     MEMBRIDGE_PROTOCOL_VERSION);
			membridge_store_be32(response + 4,
					     bootstrap->capabilities);
			membridge_store_be16(response + 8, MEMBRIDGE_MAX_BATCH);
			membridge_store_be16(response + 10,
					     MEMBRIDGE_MAX_READ_SIZE);
			membridge_store_be16(response + 12, bootstrap->port);
			membridge_store_be16(response + 14, 0);
			response_size = 16;
			break;
		case MEMBRIDGE_CMD_BATCH_READ: {
			uint16_t count = 0;
			int32_t operation_status = 0;

			status = validate_batch_request(payload, payload_size, &count);
			if (!status) {
				ret = request_worker(
					control_fd, bootstrap->worker_pid, payload,
					payload_size, count, response, &response_size,
					&operation_status);
				if (ret) {
					*control_fatal = 1;
					result = ret;
					goto out;
				}
				status = operation_status;
			}
			break;
		}
		default:
			status = -EOPNOTSUPP;
			break;
		}
		ret = send_response(client_fd, command, request_id, status,
				    response_size ? response : NULL, response_size);
		membridge_v2_wipe(payload, payload_size);
		membridge_v2_wipe(response, response_size);
		if (ret) {
			result = ret;
			break;
		}
	}
out:
	if (payload) {
		membridge_v2_wipe(payload, MEMBRIDGE_MAX_PAYLOAD);
		free(payload);
	}
	if (response) {
		membridge_v2_wipe(response, MEMBRIDGE_MAX_PAYLOAD);
		free(response);
	}
	return result;
}

static int gateway_loop(int listener_fd, int control_fd,
			const struct membridge_v2_bootstrap *bootstrap)
{
	int result = 0;

	membridge_v2_interrupt_fd = listener_fd;
	while (!membridge_v2_stop_requested) {
		int control_fatal = 0;
		int client_result = 0;
		int client_fd = accept4(listener_fd, NULL, NULL, SOCK_CLOEXEC);

		if (client_fd < 0) {
			if (errno == EINTR)
				continue;
			if (!membridge_v2_stop_requested)
				result = -errno;
			break;
		}
		membridge_v2_interrupt_fd = client_fd;
		if (!validate_proxy_peer(client_fd, bootstrap->proxy_uid) &&
		    !configure_client_socket(client_fd))
			client_result = handle_client(
				client_fd, control_fd, bootstrap, &control_fatal);
		close(client_fd);
		if (control_fatal) {
			result = client_result ? client_result : -EIO;
			break;
		}
		membridge_v2_interrupt_fd = membridge_v2_stop_requested ? -1 :
					     listener_fd;
	}
	membridge_v2_interrupt_fd = -1;
	return result;
}

int main(int argc, char **argv)
{
	static const uint8_t zero_nonce[MEMBRIDGE_V2_NONCE_SIZE];
	struct membridge_v2_peer_cred credentials;
	struct membridge_v2_bootstrap bootstrap;
	struct gateway_config config;
	uint8_t failure_nonce[MEMBRIDGE_V2_NONCE_SIZE];
	uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE];
	ssize_t read_size;
	int listener_fd = -1;
	int startup_status = 0;
	int drop_result;
	int result;

	memset(&bootstrap, 0, sizeof(bootstrap));
	memset(failure_nonce, 0, sizeof(failure_nonce));
	memset(packet, 0, sizeof(packet));
	if (parse_arguments(argc, argv, &config)) {
		usage(argv[0]);
		return 2;
	}
	result = membridge_v2_install_signal_handlers();
	if (result)
		return 1;
	if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) < 0 ||
	    getppid() != config.worker_pid)
		startup_status = -ECHILD;
	if (!startup_status)
		startup_status = validate_worker_control(&config);
	if (!startup_status)
		startup_status = membridge_v2_validate_selinux(
			MEMBRIDGE_V2_GATEWAY_DOMAIN, config.allow_unconfined_test);
	drop_result = membridge_v2_drop_gateway_privileges(
		config.gateway_uid, config.worker_pid);
	if (drop_result)
		return 1;
	if (!startup_status)
		startup_status = verify_gateway_fd_state(config.control_fd);
	result = membridge_v2_send_status(
		config.control_fd, MEMBRIDGE_V2_EXEC_READY, startup_status,
		getpid(), zero_nonce);
	if (result || startup_status)
		goto out;
	membridge_v2_interrupt_fd = config.control_fd;
	read_size = membridge_v2_recv_packet_with_fd(
		config.control_fd, packet, sizeof(packet),
		MEMBRIDGE_V2_STARTUP_TIMEOUT_MS, &credentials, &listener_fd);
	membridge_v2_interrupt_fd = -1;
	if (read_size < 0) {
		result = (int)read_size;
		goto out;
	}
	if (read_size != (ssize_t)sizeof(packet) ||
	    !membridge_v2_peer_matches(&credentials, config.worker_pid, 0, 0)) {
		result = -EACCES;
		goto out;
	}
	memcpy(failure_nonce, packet + 32, sizeof(failure_nonce));
	result = membridge_v2_decode_bootstrap(packet, &bootstrap);
	membridge_v2_wipe(packet, sizeof(packet));
	if (result) {
		(void)membridge_v2_send_status(
			config.control_fd, MEMBRIDGE_V2_FINAL_READY, result, getpid(),
			failure_nonce);
		goto out;
	}
	if (bootstrap.worker_pid != config.worker_pid ||
	    bootstrap.gateway_uid != config.gateway_uid) {
		result = -EPROTO;
		goto final_status;
	}
#ifndef MEMBRIDGE_V2_TESTING
	if ((bootstrap.flags & MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST) ||
	    bootstrap.proxy_uid != (uid_t)MEMBRIDGE_V2_PROXY_UID) {
		result = -EPERM;
		goto final_status;
	}
#endif
	result = membridge_v2_validate_listener_fd(
		listener_fd, config.socket_path, bootstrap.proxy_uid,
		bootstrap.proxy_uid, MEMBRIDGE_V2_SOCKET_MODE, 1);
final_status:
	if (membridge_v2_send_status(
		    config.control_fd, MEMBRIDGE_V2_FINAL_READY, result, getpid(),
		    bootstrap.nonce)) {
		result = result ? result : -EIO;
		goto out;
	}
	if (result)
		goto out;
	result = gateway_loop(listener_fd, config.control_fd, &bootstrap);
out:
	membridge_v2_interrupt_fd = -1;
	membridge_v2_wipe(failure_nonce, sizeof(failure_nonce));
	membridge_v2_wipe(packet, sizeof(packet));
	membridge_v2_wipe(&bootstrap, sizeof(bootstrap));
	if (listener_fd >= 0)
		close(listener_fd);
	close(config.control_fd);
	return result && !membridge_v2_stop_requested ? 1 : 0;
}
