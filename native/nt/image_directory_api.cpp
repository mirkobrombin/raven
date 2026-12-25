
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
