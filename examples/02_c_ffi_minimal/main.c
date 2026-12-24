/* Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved. */
/* Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE. */

#include "kshar/kshar_c_api.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    if (kshar_c_api_version() != KSHAR_C_API_VERSION) {
        fprintf(stderr, "C ABI version mismatch\n");
        return 1;
    }

    kshar_topology_t topo;
    memset(&topo, 0, sizeof(topo));
    if (kshar_probe_topology(&topo) != KSHAR_STATUS_OK) {
        fprintf(stderr, "Topology probe failed\n");
        return 1;
    }

    kshar_rng_t* rng = kshar_rng_create(0x9E3779B97F4A7C15ULL);
    if (rng == NULL) {
        return 1;
    }

    float tensor_data[16];
    for (size_t i = 0U; i < 16U; ++i) {
        tensor_data[i] = 2.0f;
    }

    kshar_tensor_view_t tv;
    memset(&tv, 0, sizeof(tv));
    tv.data = tensor_data;
    tv.dtype = KSHAR_DTYPE_FLOAT32;
    tv.ndim = 1U;
    tv.writable = 1U;
    tv.shape[0] = 16;
    tv.byte_strides[0] = (int64_t)sizeof(float);

    kshar_fault_campaign_spec_t fspec;
    kshar_fault_spec_init(&fspec);
    fspec.fault_kind = KSHAR_FAULT_BIT_FLIP;
    fspec.bit_region = KSHAR_REGION_MANTISSA;
    fspec.target_count = 3U;

    kshar_fault_report_t rep;
    memset(&rep, 0, sizeof(rep));
    if (kshar_execute_fault_campaign(&tv, &fspec, rng, &rep) != KSHAR_STATUS_OK) {
        kshar_rng_destroy(rng);
        return 1;
    }

    kshar_stress_spec_t sspec;
    kshar_stress_spec_init(&sspec, KSHAR_STRESS_SIMD_THROUGHPUT);
    sspec.threads = 1U;
    sspec.duration_ms = 0U;
    sspec.max_iterations = 1024U;
    sspec.pin_threads = 0U;
    sspec.param_a = 256U;

    kshar_stress_result_t sres;
    memset(&sres, 0, sizeof(sres));
    if (kshar_run_stress(&sspec, &sres, NULL) != KSHAR_STATUS_OK) {
        kshar_rng_destroy(rng);
        return 1;
    }

    kshar_hdr_t* hdr = kshar_hdr_create(1ULL, 1000000ULL, 3U);
    kshar_hdr_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    if (hdr == NULL || !kshar_hdr_record(hdr, 250ULL, 1ULL) ||
        kshar_hdr_summarize(hdr, &sum) != KSHAR_STATUS_OK) {
        kshar_hdr_destroy(hdr);
        kshar_rng_destroy(rng);
        return 1;
    }

    printf("c_ffi_minimal version=%s cores=%u mutated=%llu stress_ops=%llu p99=%.1f\n",
           kshar_version_string(), topo.logical_cores, (unsigned long long)rep.elements_mutated,
           (unsigned long long)sres.total_ops, sum.p99);

    kshar_hdr_destroy(hdr);
    kshar_rng_destroy(rng);
    return 0;
}
