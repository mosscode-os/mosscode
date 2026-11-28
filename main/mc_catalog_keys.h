/*
 * Public keys of the app catalogs the device trusts (Ed25519). The secret
 * keys are never in a repository; the official one only signs in the CI of
 * the catalog repo (mosscode-os/spores).
 */
#pragma once

#include <stdint.h>

#define MC_CATALOG_KEY_COUNT 1

static const uint8_t mc_catalog_keys[MC_CATALOG_KEY_COUNT][32] = {
    /* official catalog, 8ec2a0654787340368989b05b22e462d31266ed5441f877db7534bacb47ec005 */
    {0x8e, 0xc2, 0xa0, 0x65, 0x47, 0x87, 0x34, 0x03,
     0x68, 0x98, 0x9b, 0x05, 0xb2, 0x2e, 0x46, 0x2d,
     0x31, 0x26, 0x6e, 0xd5, 0x44, 0x1f, 0x87, 0x7d,
     0xb7, 0x53, 0x4b, 0xac, 0xb4, 0x7e, 0xc0, 0x05},
};
