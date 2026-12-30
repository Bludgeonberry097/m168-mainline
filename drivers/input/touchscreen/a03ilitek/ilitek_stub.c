// SPDX-License-Identifier: GPL-2.0
/* The A03 mainline touch bring-up does not expose the vendor APK proc API. */
int ilitek_proc_init(void)
{
    return 0;
}

void ilitek_proc_remove(void)
{
}
