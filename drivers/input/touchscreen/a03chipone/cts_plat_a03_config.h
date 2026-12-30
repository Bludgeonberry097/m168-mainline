#ifndef CTS_PLAT_A03_CONFIG_H
#define CTS_PLAT_A03_CONFIG_H

#define CFG_CTS_MAX_I2C_XFER_SIZE 48u
#define CFG_CTS_MAX_SPI_XFER_SIZE 1400u
#define CFG_CTS_DEVICE_NAME "touchpanel"
#define CFG_CTS_DRIVER_NAME "a03-chipone"
#define CONFIG_CTS_PM_GENERIC
#ifdef CONFIG_OF
#define CONFIG_CTS_OF
#endif

#endif
