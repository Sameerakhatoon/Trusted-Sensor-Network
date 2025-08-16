/* SPDX-License-Identifier: Apache-2.0 */
/*
 * main_return: returns from main at once, to test BM-STA-04 (RN-BOOT-01):
 * the startup code must record MAIN_RETURNED in BKP4R and reset.
 */
int main(void)
{
    return 0;
}
