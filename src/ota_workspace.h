// Flash replacement and whole-bank transfers run serially, with the
// SoftDevice off. Never alias the retained application-to-loader handoff.
#pragma once
#include "whole_bank.h"
typedef union {
  uint8_t hybrid[WB_PAGE * 2];
  uint32_t words[2][WB_PAGE / 4];
} ota_workspace;
typedef union {
  uint8_t cache[WB_PAGE];
  wb_block block;
} ota_page;
extern ota_workspace ota_work;
extern ota_page ota_cache;
