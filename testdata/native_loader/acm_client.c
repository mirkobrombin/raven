#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>

/* The audio compression manager: PCM to MS ADPCM and back, and a block that asks for steps larger than any sample. What Windows answers to the rest is in
   audio_codecs_client.c. */
int raven_entry(void)
{
	WAVEFORMATEX pcm = {WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
	BYTE compressed_storage[sizeof(WAVEFORMATEX) + 4 + 7 * sizeof(ADPCMCOEFSET)] = {0};
	WAVEFORMATEX *compressed = (WAVEFORMATEX *)compressed_storage;
	compressed->wFormatTag = WAVE_FORMAT_ADPCM;
	if (acmGetVersion() < 0x04000000 || acmFormatSuggest(NULL, &pcm, compressed, sizeof(compressed_storage),
		ACM_FORMATSUGGESTF_WFORMATTAG) != MMSYSERR_NOERROR || compressed->wFormatTag != WAVE_FORMAT_ADPCM)
		return 18;
	ADPCMWAVEFORMAT *adpcm = (ADPCMWAVEFORMAT *)compressed;
	if (adpcm->wSamplesPerBlock != 1012 || adpcm->wNumCoef != 7)
		return 19;
	WAVEFORMATEX suggested_pcm;
	for (DWORD i = 0; i < sizeof(suggested_pcm); ++i)
		((BYTE *)&suggested_pcm)[i] = 0xcc;
	if (acmFormatSuggest(NULL, compressed, &suggested_pcm, sizeof(suggested_pcm), 0) != MMSYSERR_NOERROR ||
		suggested_pcm.wFormatTag != WAVE_FORMAT_PCM || suggested_pcm.wBitsPerSample != 16)
		return 44;
	for (DWORD i = 0; i < sizeof(suggested_pcm); ++i)
		((BYTE *)&suggested_pcm)[i] = 0xcc;
	suggested_pcm.wBitsPerSample = 8;
	if (acmFormatSuggest(NULL, &pcm, &suggested_pcm, sizeof(suggested_pcm), ACM_FORMATSUGGESTF_WBITSPERSAMPLE) !=
		MMSYSERR_NOERROR || suggested_pcm.wBitsPerSample != 8 || suggested_pcm.nBlockAlign != 1)
		return 45;
	suggested_pcm.nChannels = 2;
	if (acmFormatSuggest(NULL, &pcm, &suggested_pcm, sizeof(suggested_pcm), ACM_FORMATSUGGESTF_NCHANNELS) != MMSYSERR_NOERROR || suggested_pcm.nBlockAlign != 4)
		return 46;
	HACMSTREAM encoder = NULL;
	if (acmStreamOpen(&encoder, NULL, &pcm, compressed, NULL, 0, 0, 0) != MMSYSERR_NOERROR || !encoder)
		return 20;
	DWORD encoded_size = 0;
	if (acmStreamSize(encoder, 2000, &encoded_size, ACM_STREAMSIZEF_SOURCE) != MMSYSERR_NOERROR || encoded_size != 512)
		return 21;
	SHORT pcm_samples[1012];
	for (DWORD i = 0; i < 1012; ++i)
		pcm_samples[i] = (SHORT)((LONG)((i * 97) % 12000) - 6000);
	BYTE encoded[512] = {0};
	ACMSTREAMHEADER encode_header = {0};
	encode_header.cbStruct = sizeof(encode_header);
	encode_header.pbSrc = (LPBYTE)pcm_samples;
	encode_header.cbSrcLength = sizeof(pcm_samples);
	encode_header.pbDst = encoded;
	encode_header.cbDstLength = sizeof(encoded);
	if (acmStreamPrepareHeader(encoder, &encode_header, 0) != MMSYSERR_NOERROR ||
		acmStreamConvert(encoder, &encode_header, ACM_STREAMCONVERTF_BLOCKALIGN) != MMSYSERR_NOERROR ||
		encode_header.cbSrcLengthUsed != sizeof(pcm_samples) || encode_header.cbDstLengthUsed != sizeof(encoded))
		return 22;
	if (acmStreamUnprepareHeader(encoder, &encode_header, 0) != MMSYSERR_NOERROR ||
		acmStreamClose(encoder, 0) != MMSYSERR_NOERROR)
		return 23;
	HACMSTREAM decoder = NULL;
	WAVEFORMATEX decoded_format = pcm;
	if (acmStreamOpen(&decoder, NULL, compressed, &decoded_format, NULL, 0, 0, 0) != MMSYSERR_NOERROR || !decoder)
		return 24;
	DWORD decoded_size = 0;
	if (acmStreamSize(decoder, 0, &decoded_size, ACM_STREAMSIZEF_SOURCE) != MMSYSERR_INVALPARAM ||
		acmStreamSize(decoder, 3000, &decoded_size, ACM_STREAMSIZEF_DESTINATION) != MMSYSERR_NOERROR || decoded_size != 512)
		return 47;
	SHORT decoded_samples[1012] = {0};
	ACMSTREAMHEADER decode_header = {0};
	decode_header.cbStruct = sizeof(decode_header);
	decode_header.pbSrc = encoded;
	decode_header.cbSrcLength = sizeof(encoded);
	decode_header.pbDst = (LPBYTE)decoded_samples;
	decode_header.cbDstLength = sizeof(decoded_samples);
	if (acmStreamConvert(decoder, &decode_header, ACM_STREAMCONVERTF_BLOCKALIGN) != ACMERR_UNPREPARED)
		return 59;
	if (acmStreamPrepareHeader(decoder, &decode_header, 0) != MMSYSERR_NOERROR ||
		acmStreamConvert(decoder, &decode_header, ACM_STREAMCONVERTF_BLOCKALIGN) != MMSYSERR_NOERROR ||
		decode_header.cbSrcLengthUsed != sizeof(encoded) || decode_header.cbDstLengthUsed != sizeof(decoded_samples))
		return 25;
	/* A block that starts at the largest delta and keeps the code that grows it fastest still decodes. The volatile index keeps the
	 * compiler from calling memset, which this fixture does not link. */
	encoded[1] = encoded[2] = 0xff;
	for (volatile DWORD i = 7; i < sizeof(encoded); ++i)
		encoded[i] = 0x88;
	if (acmStreamConvert(decoder, &decode_header, ACM_STREAMCONVERTF_BLOCKALIGN) != MMSYSERR_NOERROR ||
		decode_header.cbSrcLengthUsed != sizeof(encoded) || decode_header.cbDstLengthUsed != sizeof(decoded_samples) ||
		decoded_samples[1011] != -32768)
		return 60;
	if (acmStreamUnprepareHeader(decoder, &decode_header, 0) != MMSYSERR_NOERROR ||
		acmStreamClose(decoder, 0) != MMSYSERR_NOERROR)
		return 26;
	return 0;
}
