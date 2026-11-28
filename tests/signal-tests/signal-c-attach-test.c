/************************************************************************
 FAUST compiler
 Copyright (C) 2026 Faust contributors
 ---------------------------------------------------------------------
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU Lesser General Public License as published by
 the Free Software Foundation; either version 2.1 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU Lesser General Public License for more details.

 You should have received a copy of the GNU Lesser General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************/

#include "faust/dsp/libfaust-signal-c.h"

#include <stdio.h>

int main(void)
{
    int failures = 0;
    createLibContext();

    Signal first         = CsigInt(7);
    Signal second        = CsigInt(11);
    Signal attached      = CsigAttach(first, second);
    Signal actual_first  = NULL;
    Signal actual_second = NULL;
    int    first_value   = -1;
    int    second_value  = -1;
    if (!CisSigAttach(attached, &actual_first, &actual_second) ||
        !CisSigInt(actual_first, &first_value) || !CisSigInt(actual_second, &second_value)) {
        fprintf(stderr, "constant attach: malformed signal\n");
        failures++;
    } else {
        printf("constant attach: first=%d expected=7, second=%d expected=11\n", first_value,
               second_value);
        failures += first_value != 7 || second_value != 11;
    }

    first           = CsigInput(0);
    attached        = CsigAttach(first, second);
    actual_first    = NULL;
    actual_second   = NULL;
    int input_index = -1;
    int is_input    = CisSigAttach(attached, &actual_first, &actual_second) &&
                   CisSigInput(actual_first, &input_index);
    printf(
        "input attach: first_is_input=%d expected=1, index=%d expected=0, second_matches=%d "
        "expected=1\n",
        is_input, input_index, actual_second == second);
    failures += !is_input || input_index != 0 || actual_second != second;

    destroyLibContext();
    return failures ? 1 : 0;
}
