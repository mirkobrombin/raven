
std::optional<FileIndex> index_program(std::ifstream &file)
{
	constexpr uint32_t portable = 0x4550, debug_directory = 6, code_view = 2, entry_size = 28, section_size = 40;
	const auto start = part_of(file, 0, 0x40);
	const uint32_t header_at = word_at(start, 0x3c);
	const auto header = part_of(file, header_at, 24 + 240);
	if (word_at(header, 0) != portable || header.size() < 24 + 96)
		return std::nullopt;
	FileIndex index;
	index.stamp = word_at(header, 8);
	index.size = word_at(header, 24 + 56);
	index.stripped = (word_at(header, 20) >> 16) & 0x200;
	const bool wide = (word_at(header, 24) & 0xffff) == 0x20b;
	const size_t count_at = 24 + (wide ? 108 : 92);
	const uint32_t address = word_at(header, count_at + 4 + debug_directory * 8), size = word_at(header, count_at + 8 + debug_directory * 8);
	if (word_at(header, count_at) <= debug_directory || !address)
		return index;
	const uint32_t sections = word_at(header, 4) >> 16;
	const auto table = part_of(file, header_at + 24 + (word_at(header, 20) & 0xffff), size_t(sections) * section_size);
	for (uint32_t section = 0; section < sections; ++section) {
		const uint32_t first = word_at(table, section * section_size + 12), length = word_at(table, section * section_size + 16);
		if (address < first || address - first >= length)
			continue;
		const auto entries = part_of(file, word_at(table, section * section_size + 20) + (address - first), std::min(size, 64 * entry_size));
		for (size_t entry = 0; entry + entry_size <= entries.size(); entry += entry_size)
			if (word_at(entries, entry + 12) == code_view)
				index_code_view(file, word_at(entries, entry + 24), word_at(entries, entry + 16), index);
	}
	return index;
}

// A program database is a file of streams in blocks: the first block tells where the list of streams is, and the second stream starts
// with the version, the signature, the age and the identity.
std::optional<FileIndex> index_database(std::ifstream &file)
{
	constexpr std::string_view magic = "Microsoft C/C++ MSF 7.00\r\n\x1a" "DS";
	const auto start = part_of(file, 0, 56);
	const uint32_t block = word_at(start, 32), directory_size = word_at(start, 44);
	if (start.size() < 56 || std::memcmp(start.data(), magic.data(), magic.size()) || block < 512 || block > 65536 || directory_size < 12)
		return std::nullopt;
	const auto blocks = part_of(file, uint64_t(word_at(start, 52)) * block, std::min<uint64_t>(block, (directory_size + block - 1) / block * 4ULL));
	std::vector<uint8_t> directory;
	for (size_t at = 0; at + 4 <= blocks.size(); at += 4) {
		const auto bytes = part_of(file, uint64_t(word_at(blocks, at)) * block, block);
		directory.insert(directory.end(), bytes.begin(), bytes.end());
	}
	const uint32_t streams = word_at(directory, 0), first = word_at(directory, 4);
	if (streams < 2)
		return std::nullopt;
	const uint64_t first_blocks = first == UINT32_MAX ? 0 : (uint64_t(first) + block - 1) / block;
	const auto information = part_of(file, uint64_t(word_at(directory, size_t(4 + 4ULL * streams + 4 * first_blocks))) * block, 28);
	if (information.size() < 28)
		return std::nullopt;
	FileIndex index;
	index.signature = word_at(information, 4);
	index.age = word_at(information, 8);
	std::copy_n(information.begin() + 12, 16, index.guid.begin());
	return index;
}

// SymSrvGetFileIndexInfo(file, SYMSRV_INDEX_INFO, flags): the names in it are 261 characters long.
void file_index(KernelContext &context, ApiCall &call, bool wide)
{
	constexpr uint32_t error_file_not_found = 2, error_bad_format = 11, name_length = 261;
	const uint32_t unit = wide ? 2 : 1, name_size = name_length * unit;
	const uint32_t stripped_at = (4 + name_size + 3) & ~3U, symbols_at = stripped_at + 12 + name_size, guid_at = (symbols_at + name_size + 3) & ~3U;
	if (!call[0] || !call[1] || call.u32(2) || call.load<uint32_t>(call[1]) < guid_at + 24)
		return call.fail(error_invalid_parameter);
	const auto name = wide ? call.wide(call[0]) : from_ansi(call.narrow(call[0]), system_ansi_page());
	const auto path = context.paths.resolve(name);
	if (!path || path->denied || !path->exists)
		return call.fail(error_file_not_found);
	std::ifstream file(path->host, std::ios::binary);
	auto index = index_program(file);
	if (!index)
		index = index_database(file);
	if (!index)
		return call.fail(error_bad_format);
	const auto put = [&](uint32_t at, const std::u16string &text) {
		if (wide)
			call.put_wide(call[1] + at, text, name_length);
		else
			call.put_narrow(call[1] + at, to_ansi(text, system_ansi_page()), name_length);
	};
	put(4, name.substr(name.find_last_of(u"\\/") + 1));
	call.store<uint32_t>(call[1] + stripped_at, index->stripped);
	call.store<uint32_t>(call[1] + stripped_at + 4, index->stamp);
	call.store<uint32_t>(call[1] + stripped_at + 8, index->size);
	put(stripped_at + 12, u"");
	put(symbols_at, from_utf8(index->symbols));
	call.write(call[1] + guid_at, index->guid);
	call.store<uint32_t>(call[1] + guid_at + 16, index->signature);
	call.store<uint32_t>(call[1] + guid_at + 20, index->age);
	call.ret(1);
}

}

void register_image_directory_api(ApiRegistry &registry, KernelContext &context)
{
	registry.add("SymSrvGetFileIndexInfo", 3, [&context](ApiCall &call) { file_index(context, call, false); });
	registry.add("SymSrvGetFileIndexInfoW", 3, [&context](ApiCall &call) { file_index(context, call, true); });
	// ImageDirectoryEntryToData(base, loaded as an image, entry, size), and the section it is in.
	registry.add("ImageDirectoryEntryToData", 4, [](ApiCall &call) { directory_data(call, 0); });
	registry.add("ImageDirectoryEntryToDataEx", 5, [](ApiCall &call) { directory_data(call, call[4]); });
	registry.add("SymGetModuleInfo64", 4, [&registry](ApiCall &call) { describe_module(registry, call, false); });
	registry.add("SymGetModuleInfoW64", 4, [&registry](ApiCall &call) { describe_module(registry, call, true); });
	// Modules are looked up as they are asked for, so there is no list to take one from or to bring up to date.
	registry.add("SymUnloadModule64", 3, [](ApiCall &call) { call.ret(1); });
	registry.add("SymUnloadModule", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("SymRefreshModuleList", 1, [](ApiCall &call) { call.ret(1); });
}

}
