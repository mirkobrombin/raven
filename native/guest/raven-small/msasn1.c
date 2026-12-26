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

ASN1error_e ASN1 ASN1_GetEncoderOption(ASN1encoding_t encoding, ASN1optionparam_t *option)
{
	if (!encoding || !option)
		return ASN1_ERR_BADARGS;
	if (option->eOption != ASN1OPT_GET_RULE)
		return ASN1EncSetError(encoding, ASN1_ERR_BADARGS);
	option->eRule = encoding->eRule;
	return ASN1EncSetError(encoding, ASN1_SUCCESS);
}

ASN1error_e ASN1 ASN1_CreateDecoderEx(ASN1module_t module, ASN1decoding_t *made, ASN1octet_t *bytes, ASN1uint32_t size, ASN1decoding_t parent, ASN1uint32_t flags)
{
	(void)flags;
	if (!module || !made)
		return ASN1_ERR_BADARGS;
	decoder *const own = take_memory(sizeof *own), *const above = (decoder *)parent;
	*made = &own->seen;
	if (!own)
		return ASN1_ERR_MEMORY;
	own->seen.magic = 0x44434544;
	own->seen.module = module;
	own->seen.eRule = parent ? parent->eRule : module->eRule;
	own->seen.dwFlags = module->dwFlags;
	if (bytes && size) {
		own->seen.buf = own->seen.pos = bytes;
		own->seen.size = size;
		own->seen.dwFlags |= ASN1DECODE_SETBUFFER;
	}
	if (above) {
		own->parent = above;
		own->next = above->children;
		above->children = own;
	}
	return ASN1_SUCCESS;
}

ASN1error_e ASN1 ASN1_CreateDecoder(ASN1module_t module, ASN1decoding_t *made, ASN1octet_t *bytes, ASN1uint32_t size, ASN1decoding_t parent)
{
	return ASN1_CreateDecoderEx(module, made, bytes, size, parent, 0);
}

/* A message that breaks off leaves decoders of its inner parts behind. */
static void close_children(decoder *own)
{
	while (own->children)
		ASN1_CloseDecoder(&own->children->seen);
}

void ASN1 ASN1_CloseDecoder(ASN1decoding_t decoding)
{
	decoder *const own = (decoder *)decoding;
	if (!own)
		return;
	close_children(own);
	if (own->parent)
		for (decoder **link = &own->parent->children; *link; link = &(*link)->next)
			if (*link == own) {
				*link = own->next;
				break;
			}
	drop_memory(own);
}

static decoder *outermost(ASN1decoding_t decoding)
{
	decoder *own = (decoder *)decoding;
	while (own->parent)
		own = own->parent;
	return own;
}

static BOOL in_room(const decoder *own, const void *memory)
{
	return own->has_room && (const ASN1octet_t *)memory >= own->room && (const ASN1octet_t *)memory < own->room + own->room_size;
}

void *ASN1 ASN1DecAlloc(ASN1decoding_t decoding, ASN1uint32_t size)
{
	decoder *const own = outermost(decoding);
	void *memory = NULL;
	if (own->has_room) {
		const ASN1uint32_t whole = (size + 7) & ~7u;
		own->room_needed += whole;
		if (whole >= size && whole <= own->room_size - own->room_used) {
			memory = own->room + own->room_used;
			own->room_used += whole;
			ZeroMemory(memory, whole);
		}
	} else
		memory = take_memory(size);
	if (!memory)
		ASN1DecSetError(decoding, ASN1_ERR_MEMORY);
	return memory;
}

void *ASN1 ASN1DecRealloc(ASN1decoding_t decoding, void *memory, ASN1uint32_t size)
{
	if (!memory)
		return ASN1DecAlloc(decoding, size);
	decoder *const own = outermost(decoding);
	if (in_room(own, memory)) {
		void *const moved = ASN1DecAlloc(decoding, size);
		if (moved)
			MoveMemory(moved, memory, min(size, (ASN1uint32_t)((ASN1octet_t *)moved - (ASN1octet_t *)memory)));
		return moved;
	}
	void *const moved = LocalReAlloc(memory, size, LMEM_MOVEABLE | LMEM_ZEROINIT);
	if (!moved)
		ASN1DecSetError(decoding, ASN1_ERR_MEMORY);
	return moved;
}

void ASN1 ASN1Free(void *memory)
{
	drop_memory(memory);
}

void ASN1 ASN1_FreeDecoded(ASN1decoding_t decoding, void *data, ASN1uint32_t number)
{
	if (!decoding || !data || outermost(decoding)->has_room)
		return;
	if (number != ASN1DECFREE_NON_PDU_ID) {
		if (number >= decoding->module->cPDUs)
			return;
		const ASN1FreeFun_t release = decoding->module->apfnFreeMemory[number];
		if (release)
			release(data);
	}
	drop_memory(data);
}

ASN1error_e ASN1 ASN1_Decode(ASN1decoding_t decoding, void **data, ASN1uint32_t number, ASN1uint32_t flags, ASN1octet_t *bytes, ASN1uint32_t size)
{
	if (!decoding || !data)
		return ASN1_ERR_BADARGS;
	*data = NULL;
	ASN1DecSetError(decoding, ASN1_SUCCESS);
	if (flags & ASN1DECODE_SETBUFFER) {
		if (!bytes || !size)
			return ASN1DecSetError(decoding, ASN1_ERR_BADARGS);
		decoding->buf = decoding->pos = bytes;
		decoding->size = size;
		decoding->len = 0;
	} else if (!(flags & ASN1DECODE_APPENDED)) {
		decoding->pos = decoding->buf;
		decoding->len = 0;
	}
	decoding->bit = 0;
	if (number >= decoding->module->cPDUs)
		return ASN1DecSetError(decoding, ASN1_ERR_BADPDU);
	void *const made = ASN1DecAlloc(decoding, decoding->module->acbStructSize[number]);
	if (!made)
		return decoding->err;
	const BOOL fine = ((worker)decoding->module->BER.apfnDecoder[number])(decoding, 0, made);
	close_children((decoder *)decoding);
	if (!fine || decoding->err < 0) {
		if (decoding->err >= 0)
			ASN1DecSetError(decoding, ASN1_ERR_CORRUPT);
		ASN1_FreeDecoded(decoding, made, number);
		return decoding->err;
	}
	ASN1BERDecFlush(decoding);
	decoding->len = (ASN1uint32_t)(decoding->pos - decoding->buf);
	if (decoding->len < decoding->size)
		ASN1DecSetError(decoding, ASN1_WRN_NOEOD);
	*data = made;
	return decoding->err;
}

ASN1error_e ASN1 ASN1_SetDecoderOption(ASN1decoding_t decoding, ASN1optionparam_t *option)
{
	if (!decoding || !option)
		return ASN1_ERR_BADARGS;
	decoder *const own = outermost(decoding);
	switch (option->eOption) {
	case ASN1OPT_CHANGE_RULE: decoding->eRule = option->eRule; break;
	case ASN1OPT_SET_DECODED_BUFFER:
		own->room = option->Buffer.pbBuf;
		own->room_size = option->Buffer.cbBufSize;
		own->room_used = own->room_needed = 0;
		own->has_room = TRUE;
		break;
	case ASN1OPT_DEL_DECODED_BUFFER: own->has_room = FALSE; break;
	default: return ASN1DecSetError(decoding, ASN1_ERR_BADARGS);
	}
	return ASN1DecSetError(decoding, ASN1_SUCCESS);
}

ASN1error_e ASN1 ASN1_GetDecoderOption(ASN1decoding_t decoding, ASN1optionparam_t *option)
{
	if (!decoding || !option)
		return ASN1_ERR_BADARGS;
	const decoder *const own = outermost(decoding);
	if (option->eOption == ASN1OPT_GET_RULE)
		option->eRule = decoding->eRule;
	else if (option->eOption == ASN1OPT_GET_DECODED_BUFFER_SIZE && own->has_room)
		option->cbRequiredDecodedBufSize = own->room_needed;
	else
		return ASN1DecSetError(decoding, ASN1_ERR_BADARGS);
	return ASN1DecSetError(decoding, ASN1_SUCCESS);
}
