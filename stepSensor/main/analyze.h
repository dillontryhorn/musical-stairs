#ifndef ANALYZE_H
#define ANALYZE_H

#include <stdbool.h>

/* ============================================================
 * TYPES
 * ============================================================ */

typedef enum
{
    CURTAIN_STARTING = 0,
    CURTAIN_CLEAR,
    CURTAIN_BLOCKED,
    CURTAIN_INVALID

} curtain_status_t;


/* Each stair (0 to IR_STAIR_COUNT - 1) is filtered and reported separately. */
void set_curtain_status(unsigned stair, curtain_status_t new_status);
void process_measurement(unsigned stair, int baseline, bool saw_ir);
curtain_status_t get_curtain_status(unsigned stair);

#endif /* ANALYZE_H */
