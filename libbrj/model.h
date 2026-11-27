// MFC-J470DW data tables: media sizes, media types, margins, resolutions.
#ifndef BRJ_MODEL_H
#define BRJ_MODEL_H

#include <stdbool.h>
#include <stddef.h>

typedef struct brj_media_size_s {
  const char *pwg_name; // e.g. "iso_a4_210x297mm"
  int width, length;    // hundredths of mm
  bool borderless;      // printable with 0 margins
} brj_media_size_t;

typedef struct brj_model_s {
  const char *make_and_model; // "Brother MFC-J470DW"
  const char *device_id_mdl;  // "MFC-J470DW"
  const brj_media_size_t *sizes;
  size_t num_sizes;
  const char *const *media_types; // PWG keywords
  size_t num_media_types;
  int margin_left, margin_right, margin_top, margin_bottom; // hundredths of mm, bordered
  const int *resolutions; // dpi, ascending
  size_t num_resolutions;
} brj_model_t;

const brj_model_t *brj_model_j470dw(void);

// NULL if the model has no size with this PWG name.
const brj_media_size_t *brj_model_find_size(const brj_model_t *m,
                                            const char *pwg_name);

#endif
