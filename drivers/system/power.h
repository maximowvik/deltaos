#ifndef DRIVERS_SYSTEM_POWER_H
#define DRIVERS_SYSTEM_POWER_H

/* Базовая аппаратная перезагрузка и аварийное выключение.
 * ACPI-варианты находятся в drivers/acpi/acpi.h. */
void hw_poweroff(void);
void hw_reboot(void);

#endif /* DRIVERS_SYSTEM_POWER_H */
