/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The two sound devices as every library names them. Programs match the devices of one with those of another: a DirectSound device has the
 * GUID at the end of its endpoint's identifier, and a wave device the endpoint's name. */
#ifndef RAVEN_AUDIO_ENDPOINTS_H
#define RAVEN_AUDIO_ENDPOINTS_H

#define RAVEN_SPEAKERS_NAME "Speakers (Raven Audio)"
#define RAVEN_SPEAKERS_ID "{0.0.0.00000000}.{52415645-4e00-4155-4449-4f0000000001}"
#define RAVEN_SPEAKERS_GUID {0x52415645, 0x4e00, 0x4155, {0x44, 0x49, 0x4f, 0x00, 0x00, 0x00, 0x00, 0x01}}

#define RAVEN_MICROPHONE_NAME "Microphone (Raven Audio)"
#define RAVEN_MICROPHONE_ID "{0.0.1.00000000}.{52415645-4e00-4155-4449-4f0000000002}"
#define RAVEN_MICROPHONE_GUID {0x52415645, 0x4e00, 0x4155, {0x44, 0x49, 0x4f, 0x00, 0x00, 0x00, 0x00, 0x02}}

#endif
