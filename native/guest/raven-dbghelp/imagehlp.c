/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include <wintrust.h>
#include <imagehlp.h>

/* imagehlp.dll: opening images to read or change them, their checksums, certificates and addresses. Its other names are dbghelp's. */

typedef union headers {
	IMAGE_NT_HEADERS32 narrow;
	IMAGE_NT_HEADERS64 wide;
} headers;

static BOOL is_wide(const headers *of) { return of->narrow.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC; }

static IMAGE_DATA_DIRECTORY *directory_of(headers *of, int index)
{
	return (is_wide(of) ? of->wide.OptionalHeader.DataDirectory : of->narrow.OptionalHeader.DataDirectory) + index;
}

/* The headers of an image whose bytes are all here. */
static headers *headers_in(void *view, DWORD size)
{
	const IMAGE_DOS_HEADER *dos = view;
	if (size < sizeof *dos || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || (ULONGLONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > size)
		return NULL;
	headers *found = (headers *)((BYTE *)view + dos->e_lfanew);
	if (found->narrow.Signature != IMAGE_NT_SIGNATURE || (is_wide(found) && (ULONGLONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > size))
		return NULL;
	return found;
}

static IMAGE_SECTION_HEADER *sections_of(headers *of)
{
	return (IMAGE_SECTION_HEADER *)((BYTE *)&of->narrow.OptionalHeader + of->narrow.FileHeader.SizeOfOptionalHeader);
}

/* The bytes of the file that hold an address of the loaded image. */
static BYTE *bytes_at(headers *of, BYTE *view, DWORD size, DWORD rva, DWORD length)
{
	const IMAGE_SECTION_HEADER *section = sections_of(of);
	for (WORD i = 0; i < of->narrow.FileHeader.NumberOfSections; ++i, ++section)
		if (rva >= section->VirtualAddress && rva - section->VirtualAddress < section->SizeOfRawData) {
			const ULONGLONG at = (ULONGLONG)rva - section->VirtualAddress + section->PointerToRawData;
			return at + length <= size ? view + at : NULL;
		}
	return NULL;
}

/* The sum of the file's 16-bit words with the carries put back, without the field it is stored in, and the file's size. */
API(PIMAGE_NT_HEADERS) CheckSumMappedFile(PVOID base, DWORD size, PDWORD stored, PDWORD computed)
{
	headers *found = headers_in(base, size);
	const BYTE *bytes = base;
	const size_t field = found ? (size_t)((BYTE *)&found->narrow.OptionalHeader.CheckSum - bytes) : (size_t)-1;
	DWORD sum = 0;
	for (DWORD at = 0; at < size; at += 2) {
		if (at >= field && at < field + 4)
			continue;
		sum += bytes[at] | (at + 1 < size ? (DWORD)bytes[at + 1] << 8 : 0);
		sum = (sum & 0xffff) + (sum >> 16);
	}
	sum = (sum & 0xffff) + (sum >> 16);
	if (stored)
		*stored = found ? found->narrow.OptionalHeader.CheckSum : 0;
	if (computed)
		*computed = sum + size;
	return (IMAGE_NT_HEADERS *)found;
}

API(DWORD) MapFileAndCheckSumW(PCWSTR name, PDWORD stored, PDWORD computed)
{
	DWORD result = CHECKSUM_SUCCESS;
	const HANDLE file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return CHECKSUM_OPEN_FAILURE;
	const HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
	void *view = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : NULL;
	if (!map)
		result = CHECKSUM_MAP_FAILURE;
	else if (!view)
		result = CHECKSUM_MAPVIEW_FAILURE;
	else
		CheckSumMappedFile(view, GetFileSize(file, NULL), stored, computed);
	if (view)
		UnmapViewOfFile(view);
	if (map)
		CloseHandle(map);
	CloseHandle(file);
	return result;
}

API(DWORD) MapFileAndCheckSumA(PCSTR name, PDWORD stored, PDWORD computed)
{
	WCHAR *wide = wide_copy(name);
	const DWORD result = wide ? MapFileAndCheckSumW(wide, stored, computed) : CHECKSUM_UNICODE_FAILURE;
	release(wide);
	return result;
}

API(BOOL) MapAndLoad(PCSTR name, PCSTR path, PLOADED_IMAGE out, BOOL library, BOOL read_only)
{
	char full[MAX_PATH];
	memset(out, 0, sizeof *out);
	if (!SearchPathA(path, name, library ? ".dll" : ".exe", sizeof full, full, NULL))
		return set_error(ERROR_FILE_NOT_FOUND);
	const HANDLE file = CreateFileA(full, GENERIC_READ | (read_only ? 0 : GENERIC_WRITE), FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	const HANDLE map = CreateFileMappingW(file, NULL, read_only ? PAGE_READONLY : PAGE_READWRITE, 0, 0, NULL);
	BYTE *view = map ? MapViewOfFile(map, read_only ? FILE_MAP_READ : FILE_MAP_WRITE, 0, 0, 0) : NULL;
	const DWORD size = GetFileSize(file, NULL);
	if (map)
		CloseHandle(map);
	headers *found = view ? headers_in(view, size) : NULL;
	const size_t length = length_of(full) + 1;
	char *kept = found ? grab(length) : NULL;
	if (!kept) {
		if (view)
			UnmapViewOfFile(view);
		CloseHandle(file);
		return set_error(ERROR_BAD_EXE_FORMAT);
	}
	copy_text(kept, length, full);
	out->ModuleName = kept;
	/* A file only read is closed once it is mapped. */
	out->hFile = read_only ? INVALID_HANDLE_VALUE : file;
	if (read_only)
		CloseHandle(file);
	out->MappedAddress = view;
	out->FileHeader = (void *)found;
	out->Sections = out->LastRvaSection = sections_of(found);
	out->NumberOfSections = found->narrow.FileHeader.NumberOfSections;
	out->Characteristics = found->narrow.FileHeader.Characteristics;
	out->fSystemImage = (out->Characteristics & IMAGE_FILE_SYSTEM) != 0;
	out->fReadOnly = read_only != 0;
	out->SizeOfImage = size;
	out->Links.Flink = out->Links.Blink = &out->Links;
	return TRUE;
}

/* What was changed gets a new checksum. */
API(BOOL) UnMapAndLoad(PLOADED_IMAGE image)
{
	if (!image->MappedAddress)
		return set_error(ERROR_INVALID_PARAMETER);
	if (!image->fReadOnly) {
		DWORD stored, computed;
		headers *found = (headers *)CheckSumMappedFile(image->MappedAddress, GetFileSize(image->hFile, NULL), &stored, &computed);
		if (found && stored)
			found->narrow.OptionalHeader.CheckSum = computed;
		FlushViewOfFile(image->MappedAddress, 0);
	}
	UnmapViewOfFile(image->MappedAddress);
	if (image->hFile != INVALID_HANDLE_VALUE)
		CloseHandle(image->hFile);
	release(image->ModuleName);
	image->MappedAddress = NULL;
	image->ModuleName = NULL;
	return TRUE;
}

/* The images ImageLoad opened, found again by their names. */
static LIST_ENTRY loaded = {&loaded, &loaded};

API(PLOADED_IMAGE) ImageLoad(PCSTR name, PCSTR path)
{
	for (LIST_ENTRY *at = loaded.Flink; at != &loaded; at = at->Flink) {
		LOADED_IMAGE *one = CONTAINING_RECORD(at, LOADED_IMAGE, Links);
		if (!lstrcmpiA(one->ModuleName, name))
			return one;
	}
	LOADED_IMAGE *made = grab(sizeof *made);
	if (!made || !MapAndLoad(name, path, made, TRUE, TRUE)) {
		const DWORD error = GetLastError();
		release(made);
		SetLastError(error);
		return NULL;
	}
	made->Links.Flink = &loaded;
	made->Links.Blink = loaded.Blink;
	loaded.Blink->Flink = &made->Links;
	loaded.Blink = &made->Links;
	return made;
}

API(BOOL) ImageUnload(PLOADED_IMAGE image)
{
	for (LIST_ENTRY *at = loaded.Flink; at != &loaded; at = at->Flink)
		if (CONTAINING_RECORD(at, LOADED_IMAGE, Links) == image) {
			at->Flink->Blink = at->Blink;
			at->Blink->Flink = at->Flink;
			const BOOL done = UnMapAndLoad(image);
			release(image);
			return done;
		}
	return set_error(ERROR_INVALID_HANDLE);
}

static BOOL read_at(HANDLE file, DWORD at, void *out, DWORD size)
{
	DWORD done = 0;
	return SetFilePointer(file, (LONG)at, NULL, FILE_BEGIN) == at && ReadFile(file, out, size, &done, NULL) && done == size;
}

static BOOL write_at(HANDLE file, DWORD at, const void *bytes, DWORD size)
{
	DWORD done = 0;
	return SetFilePointer(file, (LONG)at, NULL, FILE_BEGIN) == at && WriteFile(file, bytes, size, &done, NULL) && done == size;
}

/* The certificates stand after everything else in the file, and an entry of the header says where: not an address but an offset. */
typedef struct security {
	DWORD header, entry;
	IMAGE_DATA_DIRECTORY table;
} security;

static BOOL find_security(HANDLE file, security *out)
{
	IMAGE_DOS_HEADER dos;
	headers all;
	if (!read_at(file, 0, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || !read_at(file, (DWORD)dos.e_lfanew, &all, sizeof all) ||
		all.narrow.Signature != IMAGE_NT_SIGNATURE)
		return set_error(ERROR_BAD_EXE_FORMAT);
	out->header = (DWORD)dos.e_lfanew;
	out->entry = out->header + (DWORD)((BYTE *)directory_of(&all, IMAGE_DIRECTORY_ENTRY_SECURITY) - (BYTE *)&all);
	out->table = *directory_of(&all, IMAGE_DIRECTORY_ENTRY_SECURITY);
	return TRUE;
}

enum { CERTIFICATE_HEADER = 8 };

/* The certificate of this number, its place in the file and its header. */
static BOOL find_certificate(HANDLE file, DWORD index, security *all, DWORD *at, WIN_CERTIFICATE *header)
{
	if (!find_security(file, all))
		return FALSE;
	*at = all->table.VirtualAddress;
	for (DWORD end = *at + all->table.Size; *at && *at + CERTIFICATE_HEADER <= end; --index) {
		if (!read_at(file, *at, header, CERTIFICATE_HEADER) || header->dwLength < CERTIFICATE_HEADER)
			break;
		if (!index)
			return TRUE;
		*at += (header->dwLength + 7) & ~7U;
	}
	return set_error(ERROR_INVALID_PARAMETER);
}

API(BOOL) ImageEnumerateCertificates(HANDLE file, WORD type, PDWORD count, PDWORD indices, DWORD room)
{
	security all;
	WIN_CERTIFICATE header;
	DWORD at;
	*count = 0;
	if (!find_security(file, &all))
		return FALSE;
	for (DWORD i = 0; find_certificate(file, i, &all, &at, &header); ++i)
		if (type == CERT_SECTION_TYPE_ANY || type == header.wCertificateType) {
			if (indices && *count < room)
				indices[*count] = i;
			++*count;
		}
	return TRUE;
}

API(BOOL) ImageGetCertificateHeader(HANDLE file, DWORD index, LPWIN_CERTIFICATE header)
{
	security all;
	DWORD at;
	return find_certificate(file, index, &all, &at, header);
}

API(BOOL) ImageGetCertificateData(HANDLE file, DWORD index, LPWIN_CERTIFICATE out, PDWORD size)
{
	security all;
	WIN_CERTIFICATE header;
	DWORD at;
	if (!size)
		return set_error(ERROR_INVALID_PARAMETER);
	if (!find_certificate(file, index, &all, &at, &header))
		return FALSE;
	if (*size < header.dwLength) {
		*size = header.dwLength;
		return set_error(ERROR_INSUFFICIENT_BUFFER);
	}
	return out ? read_at(file, at, out, header.dwLength) : set_error(ERROR_INVALID_PARAMETER);
}

/* The checksum of the file as it is now goes into its header. */
static BOOL refresh_checksum(HANDLE file, DWORD header)
{
	DWORD stored = 0, computed = 0;
	const DWORD size = GetFileSize(file, NULL);
	const HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
	void *view = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : NULL;
	const BOOL done = view && CheckSumMappedFile(view, size, &stored, &computed);
	if (view)
		UnmapViewOfFile(view);
	if (map)
		CloseHandle(map);
	return done && write_at(file, header + offsetof(IMAGE_NT_HEADERS32, OptionalHeader.CheckSum), &computed, 4);
}

API(BOOL) ImageAddCertificate(HANDLE file, LPWIN_CERTIFICATE certificate, PDWORD index)
{
	static const BYTE zeros[8];
	security all;
	DWORD count = 0;
	if (!find_security(file, &all) || !ImageEnumerateCertificates(file, CERT_SECTION_TYPE_ANY, &count, NULL, 0))
		return FALSE;
	if (certificate->wRevision != WIN_CERT_REVISION_1_0 && certificate->wRevision != WIN_CERT_REVISION_2_0)
		return set_error(ERROR_INVALID_PARAMETER);
	const DWORD size = GetFileSize(file, NULL), padded = (certificate->dwLength + 7) & ~7U;
	DWORD at = all.table.VirtualAddress + all.table.Size;
	if (!all.table.VirtualAddress) {
		at = (size + 7) & ~7U;
		if (!write_at(file, size, zeros, at - size))
			return FALSE;
		all.table = (IMAGE_DATA_DIRECTORY){at, 0};
	}
	all.table.Size += padded;
	if (!write_at(file, at, certificate, certificate->dwLength) || !write_at(file, at + certificate->dwLength, zeros, padded - certificate->dwLength) ||
		!write_at(file, all.entry, &all.table, sizeof all.table) || !refresh_checksum(file, all.header))
		return FALSE;
	if (index)
		*index = count;
	return TRUE;
}

API(BOOL) ImageRemoveCertificate(HANDLE file, DWORD index)
{
	security all;
	WIN_CERTIFICATE header;
	DWORD at;
	if (!find_certificate(file, index, &all, &at, &header))
		return FALSE;
	const DWORD padded = (header.dwLength + 7) & ~7U, end = all.table.VirtualAddress + all.table.Size, after = at + padded < end ? end - at - padded : 0,
		size = GetFileSize(file, NULL);
	void *rest = grab(after + 1);
	if (!rest || !read_at(file, at + padded, rest, after) || !write_at(file, at, rest, after)) {
		release(rest);
		return FALSE;
	}
	release(rest);
	/* A file somebody has mapped keeps its length, which takes nothing from the answer. */
	if (end == size && SetFilePointer(file, (LONG)(at + after), NULL, FILE_BEGIN) == at + after)
		SetEndOfFile(file);
	all.table.Size = at + after - all.table.VirtualAddress;
	if (!all.table.Size)
		all.table.VirtualAddress = 0;
	return write_at(file, all.entry, &all.table, sizeof all.table) && refresh_checksum(file, all.header);
}

/* An image whose digest is taken, and what of it stays out of that. */
typedef struct digested {
	headers *of;
	BYTE *view;
	DWORD size, level;
} digested;

typedef struct gap {
	DWORD at, end;
} gap;

static void nearer(gap *found, DWORD at, DWORD start, DWORD length)
{
	if (length && start + length > at && start < found->at)
		*found = (gap){start, start + length};
}

static DWORD place_of(const digested *image, DWORD rva)
{
	const BYTE *bytes = rva ? bytes_at(image->of, image->view, image->size, rva, 1) : NULL;
	return bytes ? (DWORD)(bytes - image->view) : image->size;
}

/* The next bytes from a place on that a digest leaves out: the resources, and of the imports what binding an image writes, which is the
   addresses and in each descriptor the date and the chain. */
static gap next_gap(const digested *image, DWORD at)
{
	const IMAGE_DATA_DIRECTORY *imports = directory_of(image->of, IMAGE_DIRECTORY_ENTRY_IMPORT), *addresses = directory_of(image->of, IMAGE_DIRECTORY_ENTRY_IAT),
		*resources = directory_of(image->of, IMAGE_DIRECTORY_ENTRY_RESOURCE);
	gap found = {image->size, image->size};
	if (!(image->level & CERT_PE_IMAGE_DIGEST_RESOURCES))
		nearer(&found, at, place_of(image, resources->VirtualAddress), resources->Size);
	if (image->level & CERT_PE_IMAGE_DIGEST_ALL_IMPORT_INFO)
		return found;
	nearer(&found, at, place_of(image, addresses->VirtualAddress), addresses->Size);
	for (DWORD entry = place_of(image, imports->VirtualAddress); entry + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= image->size; entry += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
		if (!((const IMAGE_IMPORT_DESCRIPTOR *)(image->view + entry))->Name)
			break;
		nearer(&found, at, entry + offsetof(IMAGE_IMPORT_DESCRIPTOR, TimeDateStamp), 8);
	}
	return found;
}

static BOOL holds(const IMAGE_SECTION_HEADER *section, DWORD rva) { return rva && rva >= section->VirtualAddress && rva - section->VirtualAddress < section->SizeOfRawData; }

/* The headers without what a signature or another set of resources changes, for the caller to release. */
static headers *plain_headers(const digested *image, DWORD length)
{
	headers *made = grab(length);
	if (!made)
		return NULL;
	memcpy(made, image->of, length);
	made->narrow.OptionalHeader.CheckSum = 0;
	*directory_of(made, IMAGE_DIRECTORY_ENTRY_SECURITY) = (IMAGE_DATA_DIRECTORY){0, 0};
	if (image->level & CERT_PE_IMAGE_DIGEST_RESOURCES)
		return made;
	const DWORD resources = directory_of(made, IMAGE_DIRECTORY_ENTRY_RESOURCE)->VirtualAddress, relocations = directory_of(made, IMAGE_DIRECTORY_ENTRY_BASERELOC)->VirtualAddress;
	made->narrow.OptionalHeader.SizeOfInitializedData = made->narrow.OptionalHeader.SizeOfImage = 0;
	*directory_of(made, IMAGE_DIRECTORY_ENTRY_RESOURCE) = (IMAGE_DATA_DIRECTORY){0, 0};
	directory_of(made, IMAGE_DIRECTORY_ENTRY_BASERELOC)->VirtualAddress = 0;
	IMAGE_SECTION_HEADER *section = sections_of(made);
	for (WORD i = 0; i < made->narrow.FileHeader.NumberOfSections; ++i, ++section)
		if (holds(section, resources))
			section->Misc.VirtualSize = section->VirtualAddress = section->SizeOfRawData = section->PointerToRawData = 0;
		else if (holds(section, relocations))
			section->VirtualAddress = section->PointerToRawData = 0;
	return made;
}

static BOOL give_digest(const digested *image, DIGEST_FUNCTION function, DIGEST_HANDLE handle)
{
	const DWORD start = (DWORD)((BYTE *)image->of - image->view), table = (DWORD)((BYTE *)sections_of(image->of) - (BYTE *)image->of),
		count = image->of->narrow.FileHeader.NumberOfSections, length = table + count * (DWORD)sizeof(IMAGE_SECTION_HEADER);
	if (table < sizeof(IMAGE_NT_HEADERS32) || start + (ULONGLONG)length > image->size)
		return set_error(ERROR_INVALID_PARAMETER);
	headers *plain = plain_headers(image, length);
	if (!plain)
		return FALSE;
	BOOL done = function(handle, image->view, start) && function(handle, (BYTE *)plain, table) && function(handle, (BYTE *)plain + table, length - table);
	release(plain);
	const IMAGE_SECTION_HEADER *section = sections_of(image->of);
	for (DWORD i = 0; done && i < count; ++i, ++section) {
		DWORD at = section->PointerToRawData;
		if (at >= image->size)
			continue;
		const DWORD end = section->SizeOfRawData < image->size - at ? at + section->SizeOfRawData : image->size;
		while (done && at < end) {
			const gap out = next_gap(image, at);
			const DWORD stop = out.at < end ? out.at : end;
			done = stop <= at || function(handle, image->view + at, stop - at);
			at = out.at < end ? out.end : end;
		}
	}
	return done;
}

/* Gives the caller's function what a digest of the image covers, by the level: headers and sections, never what lies outside of them. */
API(BOOL) ImageGetDigestStream(HANDLE file, DWORD level, DIGEST_FUNCTION function, DIGEST_HANDLE handle)
{
	digested image = {.size = GetFileSize(file, NULL), .level = level};
	if (!function)
		return set_error(ERROR_INVALID_PARAMETER);
	const HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
	if (!map)
		return FALSE;
	image.view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
	image.of = image.view ? headers_in(image.view, image.size) : NULL;
	const BOOL done = image.of ? give_digest(&image, function, handle) : set_error(ERROR_INVALID_PARAMETER);
	const DWORD error = GetLastError();
	if (image.view)
		UnmapViewOfFile(image.view);
	CloseHandle(map);
	SetLastError(error);
	return done;
}

/* The load configuration as the width of this library has it. */
static IMAGE_LOAD_CONFIG_DIRECTORY *configuration(PLOADED_IMAGE image, DWORD *size)
{
	headers *found = (headers *)image->FileHeader;
	const DWORD file_size = image->SizeOfImage;
	if (is_wide(found) != (sizeof(void *) == 8)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	const IMAGE_DATA_DIRECTORY *where = directory_of(found, IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG);
	void *bytes = where->VirtualAddress ? bytes_at(found, image->MappedAddress, file_size, where->VirtualAddress, 4) : NULL;
	if (!bytes)
		return NULL;
	*size = *(const DWORD *)bytes;
	if (*size < 4 || !bytes_at(found, image->MappedAddress, file_size, where->VirtualAddress, *size))
		return NULL;
	return bytes;
}

API(BOOL) GetImageConfigInformation(PLOADED_IMAGE image, PIMAGE_LOAD_CONFIG_DIRECTORY out)
{
	DWORD size = 0;
	const IMAGE_LOAD_CONFIG_DIRECTORY *found = configuration(image, &size);
	memset(out, 0, sizeof *out);
	if (found)
		memcpy(out, found, size < sizeof *out ? size : sizeof *out);
	return found != NULL;
}

API(BOOL) SetImageConfigInformation(PLOADED_IMAGE image, PIMAGE_LOAD_CONFIG_DIRECTORY in)
{
	DWORD size = 0;
	IMAGE_LOAD_CONFIG_DIRECTORY *found = image->fReadOnly ? NULL : configuration(image, &size);
	if (found)
		memcpy(found, in, size < sizeof *in ? size : sizeof *in);
	return found != NULL;
}

/* How much of the headers' room nothing uses, and where that starts. */
API(DWORD) GetImageUnusedHeaderBytes(PLOADED_IMAGE image, PDWORD unused)
{
	headers *found = (headers *)image->FileHeader;
	const DWORD start = (DWORD)((BYTE *)(image->Sections + image->NumberOfSections) - image->MappedAddress), end = found->narrow.OptionalHeader.SizeOfHeaders;
	*unused = end > start ? end - start : 0;
	return start;
}

API(BOOL) TouchFileTimes(HANDLE file, PSYSTEMTIME time)
{
	FILETIME now;
	if (!time)
		GetSystemTimeAsFileTime(&now);
	else if (!SystemTimeToFileTime(time, &now))
		return FALSE;
	return SetFileTime(file, NULL, NULL, &now);
}

/* Imports are looked up when a program starts, so an image needs no addresses put in it beforehand. */
API(BOOL) BindImageEx(DWORD flags, PCSTR name, PCSTR path, PCSTR symbols, PIMAGEHLP_STATUS_ROUTINE status) { return TRUE; }
API(BOOL) BindImage(PCSTR name, PCSTR path, PCSTR symbols) { return BindImageEx(0, name, path, symbols, NULL); }

/* Adds the difference to every address the relocations name. */
static BOOL relocate(headers *of, BYTE *view, DWORD size, LONG64 by)
{
	const IMAGE_DATA_DIRECTORY *where = directory_of(of, IMAGE_DIRECTORY_ENTRY_BASERELOC);
	if (!where->VirtualAddress || (of->narrow.FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED))
		return set_error(ERROR_BAD_EXE_FORMAT);
	for (DWORD at = 0; at + sizeof(IMAGE_BASE_RELOCATION) <= where->Size;) {
		const IMAGE_BASE_RELOCATION *page = (const void *)bytes_at(of, view, size, where->VirtualAddress + at, sizeof *page);
		if (!page || page->SizeOfBlock < sizeof *page)
			break;
		const WORD *entries = (const WORD *)bytes_at(of, view, size, where->VirtualAddress + at + sizeof *page, page->SizeOfBlock - sizeof *page);
		for (DWORD i = 0; entries && i < (page->SizeOfBlock - sizeof *page) / 2; ++i) {
			const DWORD rva = page->VirtualAddress + (entries[i] & 0xfff);
			const int kind = entries[i] >> 12, length = kind == IMAGE_REL_BASED_DIR64 ? 8 : kind == IMAGE_REL_BASED_HIGHLOW ? 4 : 2;
			BYTE *place = kind ? bytes_at(of, view, size, rva, (DWORD)length) : NULL;
			ULONG64 value = 0;
			if (!place)
				continue;
			memcpy(&value, place, (size_t)length);
			value += kind == IMAGE_REL_BASED_HIGH ? (ULONG64)by >> 16 : (ULONG64)by;
			memcpy(place, &value, (size_t)length);
		}
		at += page->SizeOfBlock;
	}
	return TRUE;
}

API(BOOL) ReBaseImage64(PCSTR name, PCSTR symbols, BOOL change, BOOL system_files, BOOL down, ULONG largest, ULONG *old_size, ULONG64 *old_base, ULONG *new_size,
	ULONG64 *new_base, ULONG stamp)
{
	enum { GRANULARITY = 0x10000 };
	LOADED_IMAGE image;
	if (!MapAndLoad(name, NULL, &image, FALSE, !change))
		return FALSE;
	headers *of = (headers *)image.FileHeader;
	const DWORD size = is_wide(of) ? of->wide.OptionalHeader.SizeOfImage : of->narrow.OptionalHeader.SizeOfImage;
	const ULONG64 base = is_wide(of) ? of->wide.OptionalHeader.ImageBase : of->narrow.OptionalHeader.ImageBase;
	const ULONG taken = (size + GRANULARITY - 1) & ~(ULONG)(GRANULARITY - 1);
	*old_size = size;
	*old_base = base;
	*new_size = taken;
	/* Of images put below each other, the end is given and the start is what it takes; the next one's place is the answer. */
	const ULONG64 wanted = down ? *new_base - taken : *new_base;
	BOOL done = TRUE;
	if ((*new_base & (GRANULARITY - 1)) || (largest && size > largest))
		done = set_error(largest && size > largest ? ERROR_INVALID_DATA : ERROR_INVALID_ADDRESS);
	else if (change && wanted != base && (done = relocate(of, image.MappedAddress, image.SizeOfImage, (LONG64)(wanted - base)))) {
		if (is_wide(of))
			of->wide.OptionalHeader.ImageBase = wanted;
		else
			of->narrow.OptionalHeader.ImageBase = (DWORD)wanted;
		if (stamp)
			of->narrow.FileHeader.TimeDateStamp = stamp;
	}
	const DWORD error = GetLastError();
	UnMapAndLoad(&image);
	if (!done)
		return set_error(error);
	/* Where the next library goes: only a program that asks for the change is told. */
	if (change)
		*new_base = down ? wanted : wanted + taken;
	return TRUE;
}

API(BOOL) ReBaseImage(PCSTR name, PCSTR symbols, BOOL change, BOOL system_files, BOOL down, ULONG largest, ULONG *old_size, ULONG_PTR *old_base, ULONG *new_size,
	ULONG_PTR *new_base, ULONG stamp)
{
	ULONG64 before = 0, after = *new_base;
	const BOOL done = ReBaseImage64(name, symbols, change, system_files, down, largest, old_size, &before, new_size, &after, stamp);
	*old_base = (ULONG_PTR)before;
	*new_base = (ULONG_PTR)after;
	return done;
}

API(BOOL) RemoveRelocations(PCHAR name) { return set_error(ERROR_NOT_SUPPORTED); }

/* Debug information in a file of its own was the older compilers' way; no image has it now. */
API(BOOL) SplitSymbols(PSTR name, PCSTR path, PSTR out, DWORD flags) { return set_error(ERROR_BAD_EXE_FORMAT); }
API(BOOL) UpdateDebugInfoFileEx(PCSTR name, PCSTR path, PSTR out, PIMAGE_NT_HEADERS32 of, DWORD checksum) { return set_error(ERROR_FILE_NOT_FOUND); }
API(BOOL) UpdateDebugInfoFile(PCSTR name, PCSTR path, PSTR out, PIMAGE_NT_HEADERS32 of) { return UpdateDebugInfoFileEx(name, path, out, of, 0); }
API(BOOL) RemovePrivateCvSymbolic(PCHAR data, PCHAR *out, ULONG *size) { return FALSE; }
API(BOOL) RemovePrivateCvSymbolicEx(PCHAR data, ULONG length, PCHAR *out, ULONG *size) { return FALSE; }
