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

ASN1error_e ASN1 ASN1_CreateEncoder(ASN1module_t module, ASN1encoding_t *made, ASN1octet_t *room, ASN1uint32_t size, ASN1encoding_t parent)
{
	if (!module || !made)
		return ASN1_ERR_BADARGS;
	encoder *const own = take_memory(sizeof *own);
	*made = &own->seen;
	if (!own)
		return ASN1_ERR_MEMORY;
	own->seen.magic = 0x44434e45;
	own->seen.module = module;
	own->seen.eRule = parent ? parent->eRule : module->eRule;
	own->seen.dwFlags = module->dwFlags;
	own->parent = (encoder *)parent;
	if (room && size) {
		own->seen.buf = own->seen.pos = room;
		own->seen.size = size;
		own->seen.dwFlags |= ASN1ENCODE_SETBUFFER;
	} else if (parent && !ASN1BEREncCheck(&own->seen, 1)) {
		drop_memory(own);
		*made = NULL;
		return ASN1_ERR_MEMORY;
	}
	return ASN1_SUCCESS;
}

/* The bytes belong to the program, which releases them with ASN1_FreeEncoded. */
void ASN1 ASN1_CloseEncoder(ASN1encoding_t encoding)
{
	drop_memory(encoding);
}

void ASN1 ASN1_CloseEncoder2(ASN1encoding_t encoding)
{
	drop_memory(encoding);
}

void ASN1 ASN1_FreeEncoded(ASN1encoding_t encoding, void *bytes)
{
	drop_memory(bytes);
	/* The size stays, and the next message starts with as much room. */
	if (encoding && encoding->buf == bytes)
		encoding->buf = encoding->pos = NULL;
}

static ASN1error_e encoding_failed(ASN1encoding_t encoding)
{
	if (encoding->err >= 0)
		ASN1EncSetError(encoding, ASN1_ERR_CORRUPT);
	encoding->len = 0;
	if (!(encoding->dwFlags & ASN1ENCODE_SETBUFFER)) {
		drop_memory(encoding->buf);
		encoding->buf = encoding->pos = NULL;
		encoding->size = 0;
	}
	return encoding->err;
}

ASN1error_e ASN1 ASN1_Encode(ASN1encoding_t encoding, void *data, ASN1uint32_t number, ASN1uint32_t flags, ASN1octet_t *room, ASN1uint32_t size)
{
	if (!encoding)
		return ASN1_ERR_BADARGS;
	ASN1EncSetError(encoding, ASN1_SUCCESS);
	if (flags & ASN1ENCODE_SETBUFFER) {
		encoding->buf = encoding->pos = room;
		encoding->size = size;
		encoding->dwFlags |= ASN1ENCODE_SETBUFFER;
		encoding->len = 0;
	} else if (flags & ASN1ENCODE_ALLOCATEBUFFER) {
		encoding->buf = encoding->pos = NULL;
		encoding->size = encoding->len = 0;
		encoding->dwFlags &= ~ASN1ENCODE_SETBUFFER;
	} else if (!(flags & ASN1ENCODE_APPEND)) {
		encoding->pos = encoding->buf;
		encoding->len = 0;
	}
	encoding->bit = 0;
	if (number >= encoding->module->cPDUs) {
		ASN1EncSetError(encoding, ASN1_ERR_BADPDU);
		return encoding_failed(encoding);
	}
	if (!((worker)encoding->module->BER.apfnEncoder[number])(encoding, 0, data) || encoding->err < 0 || !ASN1BEREncFlush(encoding))
		return encoding_failed(encoding);
	return encoding->err;
}

ASN1error_e ASN1 ASN1_SetEncoderOption(ASN1encoding_t encoding, ASN1optionparam_t *option)
{
	if (!encoding || !option)
		return ASN1_ERR_BADARGS;
	switch (option->eOption) {
	case ASN1OPT_CHANGE_RULE: encoding->eRule = option->eRule; break;
	case ASN1OPT_NOT_REUSE_BUFFER: encoding->dwFlags &= ~ASN1ENCODE_REUSEBUFFER; break;
	case ASN1OPT_REWIND_BUFFER: encoding->dwFlags |= ASN1ENCODE_REUSEBUFFER; break;
	default: return ASN1EncSetError(encoding, ASN1_ERR_BADARGS);
	}
	return ASN1EncSetError(encoding, ASN1_SUCCESS);
}
