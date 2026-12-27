// SPDX-License-Identifier: GPL-3.0-or-later
#include "rendering.h"

#include <string.h>

bool brj_auto_native(const brj_model_t *m, const brj_hbp_request_t *rq,
                     const char **reason) {
  // Defaults as in brj_hbp_resolve: A4, and plain paper for unknown types.
  const brj_media_size_t *size =
      brj_model_find_size(m, rq->media ? rq->media : "iso_a4_210x297mm");
  const char *type = rq->media_type ? rq->media_type : "stationery";
  // Envelopes go by their size, unless that is a custom one.
  bool envelope = size ? size->envelope : strcmp(type, "envelope") == 0;
  if (!brj_model_find_type(m, type) || strcmp(type, "envelope") == 0)
    type = "stationery";

  if (size && size->native_only)
    return *reason = "paper size only native has", true;
  // Dither follows the existing route. It applies to plain Draft and
  // Normal, and must not promote unchecked borderless or envelope jobs.
  // Only native saves ink.
  if (rq->ink_save)
    return *reason = "ink-save", true;
  // Not checked on paper natively yet.
  if (envelope)
    return *reason = "envelope", false;
  // Native photo printing is not checked on paper yet.
  if (strcmp(type, "photographic-glossy") == 0)
    return *reason = "glossy photo paper", false;
  // The printer would use another type (brj_passthru_media_type).
  if (strcmp(type, brj_passthru_media_type(type)) != 0)
    return *reason = "media type only native has", true;
  // Not checked on paper natively yet.
  if (!size)
    return *reason = "custom paper size", false;
  // Not checked on paper natively yet. Sizes that can't print borderless get
  // borders either way.
  if (rq->borderless && size->borderless)
    return *reason = "borderless", false;
  // The printer prints draft as normal.
  if (rq->quality == IPP_QUALITY_DRAFT)
    return *reason = "draft quality", true;
  if (strcmp(type, "stationery-inkjet") == 0)
    return *reason = "inkjet paper", false;
  return *reason = "plain paper", true;
}
