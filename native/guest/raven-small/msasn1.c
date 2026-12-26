/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* msasn1.dll: the messages of ASN.1 (X.680) in the basic encoding rules and their distinguished form (X.690), as the code that an ASN.1
 * compiler makes calls them. This part holds modules, encoders and decoders. */
#include "msasn1.h"

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved)
{
	(void)self;
	(void)reason;
	(void)reserved;
	return TRUE;
}

typedef BOOL(WINAPI *worker)(void *owner, ASN1uint32_t tag, void *data);

void *take_memory(SIZE_T size)
{
	return LocalAlloc(LPTR, size);
}

void drop_memory(void *memory)
{
	if (memory)
		LocalFree(memory);
}

BOOL refuse_encoding(ASN1encoding_t encoding, ASN1error_e error)
{
	ASN1EncSetError(encoding, error);
	return FALSE;
}

BOOL refuse_decoding(ASN1decoding_t decoding, ASN1error_e error)
{
	ASN1DecSetError(decoding, error);
	return FALSE;
}

ASN1module_t ASN1 ASN1_CreateModule(ASN1uint32_t version, ASN1encodingrule_e rule, ASN1uint32_t flags, ASN1uint32_t count, const ASN1GenericFun_t encoders[],
	const ASN1GenericFun_t decoders[], const ASN1FreeFun_t frees[], const ASN1uint32_t sizes[], ASN1magic_t name)
{
	(void)version;
	if (!encoders || !decoders || !frees || !sizes)
		return NULL;
	const ASN1module_t module = take_memory(sizeof *module);
	if (!module)
		return NULL;
	module->nModuleName = name;
	module->eRule = rule;
	module->dwFlags = flags;
	module->cPDUs = count;
	module->apfnFreeMemory = frees;
	module->acbStructSize = sizes;
	module->BER.apfnEncoder = (const ASN1BerEncFun_t *)encoders;
	module->BER.apfnDecoder = (const ASN1BerDecFun_t *)decoders;
	return module;
}

void ASN1 ASN1_CloseModule(ASN1module_t module)
{
	drop_memory(module);
}

ASN1error_e ASN1 ASN1EncSetError(ASN1encoding_t encoding, ASN1error_e error)
{
	for (encoder *each = (encoder *)encoding; each; each = each->parent)
		each->seen.err = error;
	return error;
}

ASN1error_e ASN1 ASN1DecSetError(ASN1decoding_t decoding, ASN1error_e error)
{
	for (decoder *each = (decoder *)decoding; each; each = each->parent)
		each->seen.err = error;
	return error;
}
