#define _GNU_SOURCE

#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

static volatile uint64_t watched_value __attribute__((aligned(8))) =
	0x1122334455667788ULL;
static volatile uint64_t read_sink;
static volatile uint8_t capture_first[16] __attribute__((aligned(8)));
static volatile uint8_t capture_second[12] __attribute__((aligned(8)));
static volatile uint8_t capture_third[8] __attribute__((aligned(8)));
static uint64_t event_sequence;

__attribute__((noinline, aligned(4))) static void execute_target(
	const uint8_t *first, const uint8_t *second, const uint8_t *third)
{
	read_sink ^= first[0] ^ second[0] ^ third[0];
	__asm__ __volatile__("" ::: "memory");
	read_sink ^= 0x9e3779b97f4a7c15ULL;
	__asm__ __volatile__("" ::: "memory");
}

static void prepare_capture(uint64_t sequence)
{
	unsigned int index;

	for (index = 0; index < sizeof(capture_first); index++)
		capture_first[index] = (uint8_t)(sequence + index);
	for (index = 0; index < sizeof(capture_second); index++)
		capture_second[index] =
			(uint8_t)(0x40U + sequence + index);
	for (index = 0; index < sizeof(capture_third); index++)
		capture_third[index] =
			(uint8_t)(0x80U + sequence + index);
}

static void print_event(const char *operation, uint64_t value)
{
	event_sequence++;
	printf("EVENT seq=%" PRIu64 " op=%s value=0x%016" PRIx64 "\n",
	       event_sequence, operation, value);
}

int main(void)
{
	sigset_t signals;
	long tid;

	if (setvbuf(stdout, NULL, _IONBF, 0)) {
		perror("setvbuf");
		return 1;
	}
	sigemptyset(&signals);
	sigaddset(&signals, SIGUSR1);
	sigaddset(&signals, SIGUSR2);
	sigaddset(&signals, SIGALRM);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	if (sigprocmask(SIG_BLOCK, &signals, NULL)) {
		perror("sigprocmask");
		return 1;
	}

	tid = syscall(SYS_gettid);
	if (tid <= 0) {
		perror("gettid");
		return 1;
	}
	printf("READY pid=%ld tid=%ld data=0x%016" PRIx64
	       " cap0=0x%016" PRIx64 " cap1=0x%016" PRIx64
	       " cap2=0x%016" PRIx64 " exec=0x%016" PRIx64 "\n",
	       (long)getpid(), tid, (uint64_t)(uintptr_t)&watched_value,
	       (uint64_t)(uintptr_t)capture_first,
	       (uint64_t)(uintptr_t)capture_second,
	       (uint64_t)(uintptr_t)(capture_third + 4),
	       (uint64_t)(uintptr_t)&execute_target);

	for (;;) {
		int signal_number = sigwaitinfo(&signals, NULL);

		if (signal_number < 0) {
			if (errno == EINTR)
				continue;
			perror("sigwaitinfo");
			return 1;
		}
		switch (signal_number) {
		case SIGUSR1: {
			uint64_t value = watched_value;

			read_sink = value;
			print_event("r", value);
			break;
		}
		case SIGUSR2:
			watched_value++;
			print_event("w", watched_value);
			break;
		case SIGALRM:
			prepare_capture(event_sequence + 1);
			execute_target((const uint8_t *)capture_first,
				       (const uint8_t *)capture_second,
				       (const uint8_t *)capture_third + 4);
			print_event("x", read_sink);
			break;
		case SIGTERM:
		case SIGINT:
			puts("STOP");
			return 0;
		default:
			abort();
		}
	}
}
