#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <ryzenadj.h>

/*
 * stapm-hack: minimal probe for STAPM tau control on Ryzen Mobile (Lucienne).
 *
 * What ryzenadj does under the hood (Linux):
 *   - init_ryzenadj(): CPUID family detect; opens ryzen_smu kmod sysfs if present
 *     (/sys/kernel/ryzen_smu_drv), otherwise falls back to /dev/mem + libpci.
 *     Gets MP1/PSMU SMU mailbox addresses and tests with SMU_TEST_MSG.
 *   - init_table()/refresh_table(): asks PSMU for PM table version/size/address,
 *     requests table transfer (PSMU msg 0x65 on Renoir/Lucienne), then copies the
 *     PM table from kmod pm_table or /dev/mem-mapped physical address.
 *   - Getters read float values from PM table buffer at fixed offsets:
 *       STAPM LIMIT  @ 0x00, STAPM VALUE @ 0x04
 *       FAST LIMIT   @ 0x08, FAST VALUE  @ 0x0C
 *       SLOW LIMIT   @ 0x10, SLOW VALUE  @ 0x14
 *     StapmTimeConst offset is table-version dependent (get_stapm_time()).
 *   - set_stapm_time(v): for Renoir/Lucienne sends MP1 SMU command 0x18 with
 *     arg0=v seconds. (Note: upstream ryzenadj source currently falls through to
 *     DRAGONRANGE/FIRERANGE msg 0x4e after 0x18 due to missing break; behavior
 *     depends on installed libryzenadj version.)
 *
 * This first prototype intentionally uses libryzenadj for correctness/simplicity.
 * We can replace it with direct SMU/PM-table access later for lower overhead.
 */

int main(void)
{
	if (geteuid() != 0) {
		fprintf(stderr, "Run as root (needs SMU/PCI or /dev/mem access).\n");
		return 1;
	}

	ryzen_access ry = init_ryzenadj();
	if (!ry) {
		fprintf(stderr, "init_ryzenadj failed\n");
		return 1;
	}

	int rc = init_table(ry);
	if (rc != 0) {
		fprintf(stderr, "init_table failed: %d\n", rc);
		cleanup_ryzenadj(ry);
		return 1;
	}

	rc = refresh_table(ry);
	if (rc != 0) {
		fprintf(stderr, "refresh_table failed: %d\n", rc);
		cleanup_ryzenadj(ry);
		return 1;
	}

	uint32_t cool_tau = 2u;
	printf("cpu family=%d bios_if_ver=%d table_ver=0x%08x table_size=%zu\n",
	       (int)get_cpu_family(ry), get_bios_if_ver(ry),
	       get_table_ver(ry), get_table_size(ry));
	printf("loop: load=1000ms cool=100ms; enter cool if PPT_FAST < 0.8*STAPM; leave cool if PPT_FAST > STAPM; cool tau=%u load tau=1000\n", (unsigned)cool_tau);
	printf("ts\tctrl\tstapm_W\tppt_slow_W\tppt_fast_W\ttarget_tau_s\tset_rc\n");

	uint32_t last_tau = UINT32_MAX;
	int cool_state = 0;
	struct timespec ts = { .tv_sec = 1, .tv_nsec = 0 }; /* default: load 1000 ms */
	for (;;) {
		nanosleep(&ts, NULL);

		rc = refresh_table(ry);
		if (rc != 0) {
			fprintf(stderr, "refresh_table failed: %d\n", rc);
			continue;
		}

		float stapm_value = get_stapm_value(ry);
		float slow_value = get_slow_value(ry);
		float fast_value = get_fast_value(ry);

		if (fast_value > stapm_value)
			cool_state = 0;
		else if (fast_value < 0.8f * stapm_value)
			cool_state = 1;

		uint32_t target_tau = cool_state ? cool_tau : 1000u;
		int set_rc = 0;
		if (target_tau != last_tau) {
			set_rc = set_stapm_time(ry, target_tau);
			last_tau = target_tau;
		}

		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		printf("%lld.%03ld\t%s\t%.3f\t%.3f\t%.3f\t%u\t%d\n",
		       (long long)now.tv_sec, now.tv_nsec / 1000000L,
		       cool_state ? "cool" : "load",
		       stapm_value, slow_value, fast_value, target_tau, set_rc);
		fflush(stdout);

		ts.tv_sec = cool_state ? 0 : 1;
		ts.tv_nsec = cool_state ? 100000000L : 0;
	}

	cleanup_ryzenadj(ry);
	return 0;
}
