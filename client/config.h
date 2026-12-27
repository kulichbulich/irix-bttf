/* Where the settings are, for all parts of the client.
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal
 */
#define FOLDER ".bttf"                  /* in the user's home folder */
#define CONFIG FOLDER "/bttf-client.conf"
#define OLD_CONFIG ".bttf-client"       /* until 0.6.0 */

/*
 * The file's line "Spec: N" says which rules it follows. A file without it follows 1, which is also what 0.6.0 and
 * older wrote. New lines alone don't need a new number, because an older client keeps lines that it doesn't know.
 * Raise SPEC when an older client would misunderstand the file, and OLDEST_SPEC when this one no longer
 * understands an old file. For any other number, the client asks the user what to do: see check_spec().
 */
#define SPEC 1
#define OLDEST_SPEC 1

#define NEEDS_KEY 3             /* "bttf -pair" ends with this if the user has to type the key */
