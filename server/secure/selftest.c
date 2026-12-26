/* Does this build of the encrypted connection calculate right?
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal */
#include <stdio.h>
#include "secure.h"

int main(void)
{
    int ok = secure_test();

    printf("Encryption: %s\n", ok ? "all right" : "WRONG");
    return !ok;
}
