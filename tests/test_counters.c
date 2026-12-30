/*
 * test_counters.c - check that counters going backwards give a rate of 0.
 *
 * collect_net is static, so this test includes the source file directly.
 * Build from lite/:
 *   cc -std=c99 -Wall -Wextra -pedantic -Werror tests/test_counters.c -o /tmp/test_counters -lm
 */
#include "../src/collect.c"

#include <stdio.h>
#include <stdlib.h>

static int failures = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static void net(Collector *c, Snapshot *s, unsigned long long rx,
                unsigned long long tx, double dt)
{
    char buf[512];
    snprintf(buf, sizeof buf,
             "Inter-|   Receive | Transmit\n"
             " face |bytes ...\n"
             "  demo0: %llu 0 0 0 0 0 0 0 %llu 0 0 0 0 0 0 0\n", rx, tx);
    collect_net(c, s, buf, dt);
    c->have_prev = 1;
}

int main(void)
{
    static Collector c;
    static Snapshot s;
    CpuTicks a = { 100, 200 }, b = { 150, 300 }, back = { 10, 20 };

    collector_init(&c);

    net(&c, &s, 1000, 5000, 1.0);
    check(s.nnets == 1 && s.nets[0].rx_rate == 0.0 && s.nets[0].tx_rate == 0.0,
          "first sample has no rate");

    net(&c, &s, 3000, 5400, 2.0);
    printf("  normal: rx %.1f tx %.1f\n", s.nets[0].rx_rate, s.nets[0].tx_rate);
    check(s.nets[0].rx_rate == 1000.0 && s.nets[0].tx_rate == 200.0,
          "increasing counters give the expected rates");

    net(&c, &s, 10, 20, 1.0);
    printf("  both reset: rx %.1f tx %.1f\n", s.nets[0].rx_rate, s.nets[0].tx_rate);
    check(s.nets[0].rx_rate == 0.0 && s.nets[0].tx_rate == 0.0 &&
          s.rx_rate_total == 0.0 && s.tx_rate_total == 0.0,
          "both counters reset -> 0");

    net(&c, &s, 5, 120, 1.0);
    printf("  rx reset only: rx %.1f tx %.1f\n", s.nets[0].rx_rate, s.nets[0].tx_rate);
    check(s.nets[0].rx_rate == 0.0 && s.nets[0].tx_rate == 100.0,
          "receive and transmit are checked separately");

    net(&c, &s, 105, 1, 1.0);
    printf("  tx reset only: rx %.1f tx %.1f\n", s.nets[0].rx_rate, s.nets[0].tx_rate);
    check(s.nets[0].rx_rate == 100.0 && s.nets[0].tx_rate == 0.0,
          "transmit reset -> 0, receive still counted");

    net(&c, &s, 305, 51, 1.0);
    printf("  after reset: rx %.1f tx %.1f\n", s.nets[0].rx_rate, s.nets[0].tx_rate);
    check(s.nets[0].rx_rate == 200.0 && s.nets[0].tx_rate == 50.0,
          "next interval counts from the new values");

    check(cpu_pct(&a, &b) == 50.0, "normal CPU delta");
    check(cpu_pct(&b, &back) == 0.0, "CPU counters going backwards -> 0");
    back.busy = 10;
    back.total = 400;
    check(cpu_pct(&b, &back) == 0.0, "CPU busy counter going backwards -> 0");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
