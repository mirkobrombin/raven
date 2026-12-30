#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int same(const WCHAR *left,const WCHAR *right)
{
	while(*left && *left==*right) {++left;++right;}
	return *left==*right;
}

static unsigned length(const WCHAR *text)
{
	unsigned count=0;
	while(text[count]) ++count;
	return count;
}

static void join(WCHAR *target,const WCHAR *directory,const WCHAR *name)
{
	unsigned at=0;
	for(unsigned i=0;directory[i];++i) target[at++]=directory[i];
	for(unsigned i=0;name[i];++i) target[at++]=name[i];
	target[at]=0;
}

static int bytes_equal(const char *left,const char *right,unsigned count)
{
	for(unsigned i=0;i<count;++i) if(left[i]!=right[i]) return 0;
	return 1;
}

#define CHECK(code,condition) do { if(!(condition)) return code; } while(0)

int raven_entry(void)
{
	WCHAR temp[260],work[260],path[260],copy[260],moved[260],upper[260],pattern[260];
	CHECK(1,GetTempPathW(260,temp)>3);
	join(work,temp,L"raven-file-test\\");
	WCHAR work_no_slash[260];
	join(work_no_slash,temp,L"raven-file-test");
	// Leftovers from an interrupted earlier run would hide real failures.
	WCHAR cleanup[260];
	join(cleanup,work,L"hello.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"moved.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"copy.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"persist.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"second.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"link.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"hard.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"current"); RemoveDirectoryW(cleanup);
	join(cleanup,work,L"linked\\kept.txt"); DeleteFileW(cleanup);
	join(cleanup,work,L"linked"); RemoveDirectoryW(cleanup);
	RemoveDirectoryW(work_no_slash);
	CHECK(2,CreateDirectoryW(work_no_slash,0));
	CHECK(3,!CreateDirectoryW(work_no_slash,0) && GetLastError()==ERROR_ALREADY_EXISTS);
	CHECK(4,(GetFileAttributesW(work_no_slash)&FILE_ATTRIBUTE_DIRECTORY)!=0);

	join(path,work,L"hello.txt");
	HANDLE file=CreateFileW(path,GENERIC_WRITE,0,0,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(5,file!=INVALID_HANDLE_VALUE);
	DWORD done=0;
	CHECK(6,WriteFile(file,"hello world",11,&done,0) && done==11);
	LARGE_INTEGER size;
	CHECK(7,GetFileSizeEx(file,&size) && size.QuadPart==11);
	CHECK(8,CloseHandle(file));
	file=CreateFileW(path,GENERIC_WRITE,0,0,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(9,file==INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_EXISTS);

	file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,0,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(10,file!=INVALID_HANDLE_VALUE);
	char buffer[32];
	CHECK(11,ReadFile(file,buffer,32,&done,0) && done==11 && bytes_equal(buffer,"hello world",11));
	CHECK(12,ReadFile(file,buffer,32,&done,0) && done==0);
	LARGE_INTEGER offset;
	offset.QuadPart=-5;
	LARGE_INTEGER position;
	CHECK(13,SetFilePointerEx(file,offset,&position,FILE_END) && position.QuadPart==6);
	CHECK(14,ReadFile(file,buffer,5,&done,0) && done==5 && bytes_equal(buffer,"world",5));
	CHECK(15,!WriteFile(file,"x",1,&done,0) && GetLastError()==ERROR_ACCESS_DENIED);
	CloseHandle(file);

	// Windows file names ignore case; the host file system does not.
	join(upper,work,L"HELLO.TXT");
	file=CreateFileW(upper,GENERIC_READ,0,0,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(16,file!=INVALID_HANDLE_VALUE);
	CloseHandle(file);
	CHECK(17,(GetFileAttributesW(path)&FILE_ATTRIBUTE_DIRECTORY)==0);

	join(copy,work,L"copy.txt");
	const FILETIME written={0x89abcdef,0x01d00000};
	file=CreateFileW(path,GENERIC_WRITE,0,0,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(37,file!=INVALID_HANDLE_VALUE && SetFileTime(file,0,0,&written) && CloseHandle(file));
	CHECK(18,CopyFileW(path,copy,TRUE));
	WIN32_FILE_ATTRIBUTE_DATA copied;
	CHECK(38,GetFileAttributesExW(copy,GetFileExInfoStandard,&copied));
	CHECK(39,copied.ftLastWriteTime.dwLowDateTime==written.dwLowDateTime &&
		copied.ftLastWriteTime.dwHighDateTime==written.dwHighDateTime);
	CHECK(19,!CopyFileW(path,copy,TRUE) && GetLastError()==ERROR_FILE_EXISTS);
	WIN32_FILE_ATTRIBUTE_DATA kept;
	CHECK(97,!CopyFileW(copy,copy,FALSE) && GetLastError()==ERROR_SHARING_VIOLATION);
	CHECK(98,GetFileAttributesExW(copy,GetFileExInfoStandard,&kept) && kept.nFileSizeLow==copied.nFileSizeLow && kept.nFileSizeLow);
	const FILETIME changed={0x12345678,0x01d10000};
	file=CreateFileW(copy,GENERIC_WRITE,0,0,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(40,file!=INVALID_HANDLE_VALUE && SetFileTime(file,0,0,&changed) && CloseHandle(file));
	CHECK(41,CopyFileExW(path,copy,0,0,0,0));
	CHECK(42,GetFileAttributesExW(copy,GetFileExInfoStandard,&copied) &&
		copied.ftLastWriteTime.dwLowDateTime==written.dwLowDateTime &&
		copied.ftLastWriteTime.dwHighDateTime==written.dwHighDateTime);
	join(moved,work,L"moved.txt");
	CHECK(20,MoveFileExW(copy,moved,0));
	CHECK(21,GetFileAttributesW(copy)==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND);
	CHECK(22,!MoveFileExW(path,moved,0) && GetLastError()==ERROR_ALREADY_EXISTS);
	// 7-Zip renames the archive it wrote from its temporary name this way: a move with no progress to report.
	CHECK(56,MoveFileWithProgressW(moved,copy,0,0,0) && GetFileAttributesW(moved)==INVALID_FILE_ATTRIBUTES);
	CHECK(57,!MoveFileWithProgressW(copy,path,0,0,0) && GetLastError()==ERROR_ALREADY_EXISTS);
	CHECK(58,MoveFileWithProgressW(copy,moved,0,0,MOVEFILE_REPLACE_EXISTING) && GetFileAttributesW(copy)==INVALID_FILE_ATTRIBUTES);

	join(pattern,work,L"*.txt");
	WIN32_FIND_DATAW data;
	HANDLE find=FindFirstFileW(pattern,&data);
	CHECK(23,find!=INVALID_HANDLE_VALUE && same(data.cFileName,L"hello.txt") && data.nFileSizeLow==11);
	CHECK(24,FindNextFileW(find,&data) && same(data.cFileName,L"moved.txt"));
	CHECK(25,!FindNextFileW(find,&data) && GetLastError()==ERROR_NO_MORE_FILES);
	CHECK(26,FindClose(find));
	join(pattern,work,L"*.txt");
	find=FindFirstFileExW(pattern,FindExInfoStandard,&data,FindExSearchLimitToDirectories,0,0);
	CHECK(52,find!=INVALID_HANDLE_VALUE && same(data.cFileName,L"hello.txt") && FindClose(find));
	join(pattern,work,L"nothing*");
	find=FindFirstFileW(pattern,&data);
	CHECK(27,find==INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_NOT_FOUND);
	// A directory named with a backslash at its end is not found: 7-Zip then looks again without it, and opens the folder.
	join(pattern,work,L"");
	find=FindFirstFileW(pattern,&data);
	CHECK(59,find==INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_NOT_FOUND);

	WCHAR full[260],*part=0;
	CHECK(28,GetFullPathNameW(L"C:\\a\\b\\..\\c.txt",260,full,&part)==10 && same(full,L"C:\\a\\c.txt") && part==full+5);
	/* Device and UNC paths keep their root; only what follows it is normalized. */
	CHECK(53,GetFullPathNameW(L"\\\\.\\pipe\\one\\..\\two",260,full,&part)==12 && same(full,L"\\\\.\\pipe\\two") && part==full+9);
	CHECK(54,GetFullPathNameW(L"\\\\server\\share\\a\\..\\..\\b",260,full,0)==16 && same(full,L"\\\\server\\share\\b"));
	CHECK(55,GetFullPathNameW(L"\\\\?\\C:\\a\\..\\b",260,full,0)==13 && same(full,L"\\\\?\\C:\\a\\..\\b"));
	CHECK(29,SetCurrentDirectoryW(work_no_slash));
	WCHAR current[260];
	CHECK(30,GetCurrentDirectoryW(260,current)==length(work_no_slash) && same(current,work_no_slash));
	join(full,work,L"relative.txt");
	file=CreateFileW(L"relative.txt",GENERIC_WRITE,0,0,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(31,file!=INVALID_HANDLE_VALUE);
	CloseHandle(file);
	CHECK(32,GetFileAttributesW(full)!=INVALID_FILE_ATTRIBUTES);
	DeleteFileW(full);

	// CreateFile2 opens as CreateFileW does, with its flags and attributes in the extended parameters or none at all.
	struct {DWORD size,attributes,flags,quality;SECURITY_ATTRIBUTES *security;HANDLE template_file;} extended={sizeof extended,FILE_ATTRIBUTE_NORMAL,FILE_FLAG_SEQUENTIAL_SCAN,0,0,0};
	HANDLE (WINAPI *create_file2)(const WCHAR *,DWORD,DWORD,DWORD,void *)=(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"CreateFile2");
	CHECK(37,create_file2!=0);
	join(full,work,L"second.txt");
	file=create_file2(full,GENERIC_WRITE,0,CREATE_NEW,&extended);
	CHECK(38,file!=INVALID_HANDLE_VALUE && WriteFile(file,"two",3,&done,0) && done==3);
	CloseHandle(file);
	CHECK(39,create_file2(full,GENERIC_READ,0,CREATE_NEW,0)==INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_EXISTS);
	file=create_file2(full,GENERIC_READ,FILE_SHARE_READ,OPEN_EXISTING,0);
	CHECK(40,file!=INVALID_HANDLE_VALUE && GetFileSize(file,0)==3);
	// The volume keeps no cached signing levels, and says so for a file it knows.
	BOOL (WINAPI *get_level)(HANDLE,ULONG *,ULONG *,BYTE *,ULONG *,ULONG *)=(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetCachedSigningLevel");
	BOOL (WINAPI *set_level)(HANDLE *,ULONG,ULONG,HANDLE)=(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"SetCachedSigningLevel");
	ULONG level_flags=0,level=0;
	CHECK(42,get_level && set_level && !get_level(file,&level_flags,&level,0,0,0) && GetLastError()==ERROR_NOT_SUPPORTED);
	CHECK(43,!set_level(0,0,0,file) && GetLastError()==ERROR_NOT_SUPPORTED);
	// An open file's volume and its drive have one serial number, whichever call asks for it.
	LONG (WINAPI *query_volume)(HANDLE,ULONG_PTR *,void *,ULONG,ULONG)=(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryVolumeInformationFile");
	LONG (WINAPI *query_file)(HANDLE,ULONG_PTR *,void *,ULONG,ULONG)=(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationFile");
	BY_HANDLE_FILE_INFORMATION described;
	ULONG_PTR status_block[2];
	ULONGLONG volume[3]={0},identity[3]={0};
	DWORD by_handle=0;
	CHECK(66,query_volume && query_file && GetFileInformationByHandle(file,&described));
	CHECK(67,!query_volume(file,status_block,volume,sizeof(volume),1) && (DWORD)volume[1]==described.dwVolumeSerialNumber);
	CHECK(68,!query_file(file,status_block,identity,sizeof(identity),59) && (DWORD)identity[0]==described.dwVolumeSerialNumber);
	CHECK(69,GetVolumeInformationByHandleW(file,0,0,&by_handle,0,0,0,0) && by_handle==described.dwVolumeSerialNumber);
	WCHAR drive[4]={temp[0],L':',L'\\',0};
	DWORD by_name=0;
	CHECK(70,GetVolumeInformationW(drive,0,0,&by_name,0,0,0,0) && by_name==described.dwVolumeSerialNumber);
	// A file of another host file system (the prefix's sandbox.conf grants it) is on another volume, which every call agrees on.
	HANDLE other=CreateFileW(L"Z:\\proc\\version",GENERIC_READ,FILE_SHARE_READ,0,OPEN_EXISTING,0,0);
	BY_HANDLE_FILE_INFORMATION elsewhere;
	CHECK(71,other!=INVALID_HANDLE_VALUE && GetFileInformationByHandle(other,&elsewhere) && elsewhere.dwVolumeSerialNumber!=described.dwVolumeSerialNumber);
	CHECK(72,!query_volume(other,status_block,volume,sizeof(volume),1) && (DWORD)volume[1]==elsewhere.dwVolumeSerialNumber &&
		GetVolumeInformationByHandleW(other,0,0,&by_handle,0,0,0,0) && by_handle==elsewhere.dwVolumeSerialNumber);
	CloseHandle(other);
	CloseHandle(file);
	CHECK(41,DeleteFileW(full));

	// A relative symbolic link reads through to its target and shows as a reparse point; a hard link is the same file under a second name.
	BOOLEAN (WINAPI *symbolic_link)(const WCHAR *,const WCHAR *,DWORD)=(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"CreateSymbolicLinkW");
	BOOL (WINAPI *hard_link)(const WCHAR *,const WCHAR *,SECURITY_ATTRIBUTES *)=(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"CreateHardLinkW");
	join(full,work,L"link.txt");
	CHECK(44,symbolic_link && hard_link && symbolic_link(full,L"HELLO.TXT",0));
	CHECK(45,!symbolic_link(full,L"hello.txt",0) && GetLastError()==ERROR_ALREADY_EXISTS);
	CHECK(46,(GetFileAttributesW(full)&FILE_ATTRIBUTE_REPARSE_POINT)!=0);
	file=CreateFileW(full,GENERIC_READ,FILE_SHARE_READ,0,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(47,file!=INVALID_HANDLE_VALUE && ReadFile(file,buffer,32,&done,0) && done==11 && bytes_equal(buffer,"hello world",11));
	CloseHandle(file);
	CHECK(48,DeleteFileW(full) && GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES);
	join(full,work,L"hard.txt");
	CHECK(49,hard_link(full,path,0) && GetFileAttributesW(full)!=INVALID_FILE_ATTRIBUTES);
	CHECK(50,!hard_link(full,path,0) && GetLastError()==ERROR_ALREADY_EXISTS);
	CHECK(51,DeleteFileW(full) && GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES);
	// Removing a link to a folder that holds files removes the link and leaves the folder.
	WCHAR folder[260],inner[260];
	join(folder,work,L"linked");
	join(inner,folder,L"\\kept.txt");
	join(full,work,L"current");
	file=CreateDirectoryW(folder,0) ? CreateFileW(inner,GENERIC_WRITE,0,0,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,0) : INVALID_HANDLE_VALUE;
	CHECK(60,file!=INVALID_HANDLE_VALUE && symbolic_link(full,L"linked",SYMBOLIC_LINK_FLAG_DIRECTORY));
	CloseHandle(file);
	CHECK(61,RemoveDirectoryW(full) && GetFileAttributesW(full)==INVALID_FILE_ATTRIBUTES && GetFileAttributesW(inner)!=INVALID_FILE_ATTRIBUTES);
	// A listing names the link's kind; a handle opened on the link itself deletes the link, as std::filesystem::remove does.
	WIN32_FIND_DATAW found;
	CHECK(63,symbolic_link(full,L"linked",SYMBOLIC_LINK_FLAG_DIRECTORY) && (file=FindFirstFileW(full,&found))!=INVALID_HANDLE_VALUE &&
		FindClose(file) && found.dwReserved0==IO_REPARSE_TAG_SYMLINK);
	file=CreateFileW(full,DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,0,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,0);
	FILE_DISPOSITION_INFO doomed={TRUE};
	CHECK(64,file!=INVALID_HANDLE_VALUE && SetFileInformationByHandle(file,FileDispositionInfo,&doomed,sizeof doomed));
	CloseHandle(file);
	CHECK(65,GetFileAttributesW(full)==INVALID_FILE_ATTRIBUTES && GetFileAttributesW(inner)!=INVALID_FILE_ATTRIBUTES);
	CHECK(62,DeleteFileW(inner) && RemoveDirectoryW(folder));

	// The last file stays behind so the test driver can check the host file system independently.
	WCHAR kept[260];
	join(kept,work,L"persist.txt");
	file=CreateFileW(kept,GENERIC_WRITE,0,0,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,0);
	CHECK(33,file!=INVALID_HANDLE_VALUE && WriteFile(file,"persisted by raven\n",19,&done,0) && done==19);
	CloseHandle(file);

	CHECK(34,DeleteFileW(path) && DeleteFileW(moved));
	CHECK(35,!DeleteFileW(path) && GetLastError()==ERROR_FILE_NOT_FOUND);
	CHECK(36,!RemoveDirectoryW(work_no_slash));
	return 0;
}
