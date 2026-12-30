#ifndef A03_CHIPONE_CTS_CONFIG_H
#define A03_CHIPONE_CTS_CONFIG_H

#define CFG_CTS_DRIVER_MAJOR_VERSION 1
#define CFG_CTS_DRIVER_MINOR_VERSION 34
#define CFG_CTS_DRIVER_PATCH_VERSION 0
#define CFG_CTS_DRIVER_VERSION "v1.34.0-a03"

#define CFG_CTS_HAS_RESET_PIN
#define CONFIG_CTS_SPI_HOST
#define CFG_CTS_SPI_SPEED_KHZ 5000u
#define CFG_CTS_HANDLE_IRQ_USE_WORKQUEUE
#define CFG_CTS_MAKEUP_EVENT_UP

/* No automatic firmware download/flash in the first mainline bring-up. */
#define CONFIG_CTS_SLOTPROTOCOL
#define CONFIG_CTS_SYSFS
#define CONFIG_CTS_CDEV
#define CONFIG_CTS_CHARGER_DETECT
#define CONFIG_CTS_EARJACK_DETECT
#ifdef CONFIG_PROC_FS
#define CONFIG_CTS_LEGACY_TOOL
#define CFG_CTS_TOOL_PROC_FILENAME "icn85xx_tool"
#endif

#ifdef CONFIG_OF
#define CONFIG_CTS_OF
#define CFG_CTS_OF_DEVICE_ID_NAME "touchpanel"
#define CFG_CTS_OF_INT_GPIO_NAME "irq-gpio"
#define CFG_CTS_OF_RST_GPIO_NAME "rst-gpio"
#define CFG_CTS_OF_X_RESOLUTION_NAME "chipone,x-res"
#define CFG_CTS_OF_Y_RESOLUTION_NAME "chipone,y-res"
#endif

#define CFG_CTS_MAX_TOUCH_NUM 10

#include "cts_plat_a03_config.h"

#endif
