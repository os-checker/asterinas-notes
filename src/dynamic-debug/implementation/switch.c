// SPDX-License-Identifier: MPL-2.0
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <x86intrin.h>

#define CONTROL "/proc/dynamic_debug/control"
#define REPS 64
#define SAMPLES 21

struct group {
	const char *backend, *module;
	unsigned line, count;
};

/* Source lines in the tree with kernel-gate-bench.patch applied. */
static const struct group groups[] = {
	{ "atomic", "aster_core::syscall::getcwd", 15, 1 },
	{ "branch", "aster_core::syscall::chdir", 39, 1 },
	{ "atomic", "aster_core::syscall::chdir::gate_bench::atomic", 0, 32 },
	{ "branch", "aster_core::syscall::chdir::gate_bench::branch", 0, 32 },
};

static void verify(const struct group *g, const char *expected)
{
	FILE *fp = fopen(CONTROL, "r");
	if (!fp)
		exit(2);
	char row[2048], module[512], path[512], state[16];
	unsigned hits = 0;
	while (fgets(row, sizeof(row), fp)) {
		if (sscanf(row, "%*u %511s %511s %15s", path, module, state) != 3)
			exit(3);
		if (strcmp(module, g->module))
			continue;
		char *line = strrchr(path, ':');
		if (!line)
			exit(4);
		if (g->line && strtoul(line + 1, NULL, 10) != g->line)
			continue;
		if (strcmp(state, expected))
			exit(5);
		hits++;
	}
	if (ferror(fp) || fclose(fp) || hits != g->count)
		exit(6);
}

static unsigned long long ticks(void)
{
	_mm_lfence();
	unsigned long long value = __rdtsc();
	_mm_lfence();
	return value;
}

int main(void)
{
	int fd = open(CONTROL, O_WRONLY);
	if (fd < 0)
		return 1;
	for (int sample = 0; sample <= SAMPLES; sample++) {
		for (int i = 0; i < 4; i++) {
			const struct group *g = &groups[i ^ (sample & 1)];
			char cmd[256];
			int len = snprintf(cmd, sizeof(cmd), "module %s ", g->module);
			if (g->line)
				len += snprintf(cmd + len, sizeof(cmd) - len, "line %u ", g->line);
			strcpy(cmd + len, "+p");
			len += 2;
			unsigned long long totals[4] = { 0 };
			verify(g, "=_");
			for (int r = 0; r < REPS; r++) {
				for (int j = 0; j < 4; j++) {
					cmd[len - 2] = j < 2 ? '+' : '-';
					unsigned long long start = ticks();
					ssize_t n = write(fd, cmd, len);
					unsigned long long end = ticks();
					if (n != len)
						return 7;
					totals[j] += end - start;
					if (r == 0 && j == 0)
						verify(g, "=p");
				}
			}
			verify(g, "=_");
			if (sample)
				printf("SWITCH,%d,%s,%u,%d,%llu,%llu,%llu,%llu\n",
				       sample, g->backend, g->count, REPS,
				       totals[0], totals[1], totals[2], totals[3]);
		}
	}
	return close(fd);
}
