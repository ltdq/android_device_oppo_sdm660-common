// SPDX-License-Identifier: Apache-2.0

/*
 * The sensor module can notify an optional private property provider.
 * No provider is registered in the open camera HAL. Match the original
 * fallback: reads return zero and notifications have no side effects.
 */
int getproperty_callback_wrapper(void)
{
    return 0;
}

void setproperty_callback_wrapper(void)
{
}
