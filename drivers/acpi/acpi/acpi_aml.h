#ifndef DELTA_ACPI_AML_H
#define DELTA_ACPI_AML_H

#include <stdint.h>

/* AML namespace / interpreter used by the external ACPI driver.
 * Supports DSDT/SSDT namespace construction, OperationRegion fields,
 * method evaluation (control flow, arithmetic, packages, buffers) and
 * evaluation of the ACPI predefined objects needed for power/thermal/
 * battery/lid management. */

void acpi_aml_reset(void);
int acpi_aml_load(const uint8_t *aml, uint32_t length);
unsigned acpi_aml_object_count(void);
unsigned acpi_aml_method_count(void);
int acpi_aml_load_error(void);

/* Evaluate \_S5_ / \_S3_ packages to obtain SLP_TYPa/SLP_TYPb. */
int acpi_aml_eval_sleep(int state, unsigned *typa, unsigned *typb);

/* Evaluate predefined device methods. Return 1 when found and evaluated. */
int acpi_aml_eval_lid(int *lid);
int acpi_aml_eval_battery(int *present, int *state, int *percent,
                          int *remaining);
int acpi_aml_eval_thermal(int *temp_c);

/* Evaluate a method/name by absolute or relative path (debug/tests). */
int acpi_aml_eval_int(const char *path, int64_t *value);

#endif /* DELTA_ACPI_AML_H */
