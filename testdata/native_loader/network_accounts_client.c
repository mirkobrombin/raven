/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The user's account and groups, the computer in its workgroup and the lists that hold nothing. The exit code names the first check that
 * failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <lm.h>
#include <dsrole.h>

static WCHAR user[257], computer[MAX_COMPUTERNAME_LENGTH + 1];

static int users(void)
{
	USER_INFO_3 *all;
	USER_INFO_23 *one;
	GROUP_USERS_INFO_0 *groups;
	LOCALGROUP_USERS_INFO_0 *local;
	DWORD read = 0, total = 0;
	int administrator = 0;
	if (NetUserEnum(NULL, 3, FILTER_NORMAL_ACCOUNT, (BYTE **)&all, MAX_PREFERRED_LENGTH, &read, &total, NULL) || read != 1 || total != 1)
		return 10;
	if (lstrcmpiW(all->usri3_name, user) || all->usri3_priv != USER_PRIV_ADMIN || !(all->usri3_flags & UF_NORMAL_ACCOUNT) || all->usri3_acct_expires != TIMEQ_FOREVER ||
		all->usri3_units_per_week != UNITS_PER_WEEK || all->usri3_primary_group_id != DOMAIN_GROUP_RID_USERS || !all->usri3_profile || all->usri3_password_expired || NetApiBufferFree(all))
		return 11;
	if (NetUserGetInfo(NULL, user, 23, (BYTE **)&one) || !IsValidSid(one->usri23_user_sid) || NetApiBufferFree(one))
		return 12;
	if (NetUserGetInfo(NULL, L"no such user", 1, (BYTE **)&one) != NERR_UserNotFound || one)
		return 13;
	if (NetUserGetGroups(computer, user, 0, (BYTE **)&groups, MAX_PREFERRED_LENGTH, &read, &total) || read != 1 || lstrcmpW(groups->grui0_name, L"None") || NetApiBufferFree(groups))
		return 14;
	if (NetUserGetLocalGroups(NULL, user, 0, LG_INCLUDE_INDIRECT, (BYTE **)&local, MAX_PREFERRED_LENGTH, &read, &total))
		return 15;
	for (DWORD at = 0; at < read; ++at)
		administrator |= !lstrcmpW(local[at].lgrui0_name, L"Administrators");
	NetApiBufferFree(local);
	return administrator ? 0 : 16;
}

static int groups(void)
{
	LOCALGROUP_INFO_1 *groups;
	LOCALGROUP_MEMBERS_INFO_2 *members;
	DWORD read = 0, total = 0;
	if (NetLocalGroupEnum(NULL, 1, (BYTE **)&groups, MAX_PREFERRED_LENGTH, &read, &total, NULL) || read < 2 || !groups[1].lgrpi1_comment[0] || NetApiBufferFree(groups))
		return 20;
	if (NetLocalGroupGetMembers(NULL, L"Administrators", 2, (BYTE **)&members, MAX_PREFERRED_LENGTH, &read, &total, NULL) || read != 1 ||
		members->lgrmi2_sidusage != SidTypeUser || !IsValidSid(members->lgrmi2_sid) || lstrlenW(members->lgrmi2_domainandname) != lstrlenW(computer) + 1 + lstrlenW(user))
		return 21;
	NetApiBufferFree(members);
	return NetLocalGroupAdd(NULL, 0, (BYTE *)&(LOCALGROUP_INFO_0){user}, NULL) == ERROR_ACCESS_DENIED ? 0 : 22;
}

static int network(void)
{
	SERVER_INFO_101 *server;
	DSROLE_PRIMARY_DOMAIN_INFO_BASIC *role;
	BYTE *buffer = (BYTE *)1;
	DWORD read = 1, total = 1;
	if (NetServerGetInfo(NULL, 101, (BYTE **)&server) || server->sv101_platform_id != PLATFORM_ID_NT || lstrcmpiW(server->sv101_name, computer) || !(server->sv101_type & SV_TYPE_WORKSTATION) || NetApiBufferFree(server))
		return 30;
	if (NetShareEnum(NULL, 1, &buffer, MAX_PREFERRED_LENGTH, &read, &total, NULL) || buffer || read || total)
		return 31;
	if (NetShareEnum(L"\\\\no-such-machine", 1, &buffer, MAX_PREFERRED_LENGTH, &read, &total, NULL) != ERROR_BAD_NETPATH)
		return 32;
	if (DsRoleGetPrimaryDomainInformation(NULL, DsRolePrimaryDomainInfoBasic, (BYTE **)&role) || role->MachineRole != DsRole_RoleStandaloneWorkstation || lstrcmpW(role->DomainNameFlat, L"WORKGROUP") || role->DomainNameDns)
		return 33;
	DsRoleFreeMemory(role);
	return NetGetDCName(NULL, NULL, &buffer) == NERR_DCNotFound ? 0 : 34;
}

int raven_entry(void)
{
	DWORD size = 257, length = MAX_COMPUTERNAME_LENGTH + 1;
	int failed;
	if (!GetUserNameW(user, &size) || !GetComputerNameW(computer, &length))
		return 1;
	(void)((failed = users()) || (failed = groups()) || (failed = network()));
	return failed;
}
