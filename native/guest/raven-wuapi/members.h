/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The members of the update agent's interfaces, for callers that go by name. */
#ifndef RAVEN_WUAPI_MEMBERS_H
#define RAVEN_WUAPI_MEMBERS_H

static const __attribute__((unused)) member session_members[] = {
	{L"ClientApplicationID", 7, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020001}, {L"ClientApplicationID", 8, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60020001},
	{L"ReadOnly", 9, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002}, {L"WebProxy", 10, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020003},
	{L"WebProxy", 11, DISPATCH_PROPERTYPUT, "u", 0, 0, 0x60020003}, {L"CreateUpdateSearcher", 12, DISPATCH_METHOD, "", 'u', 0, 0x60020004},
	{L"CreateUpdateDownloader", 13, DISPATCH_METHOD, "", 'u', 0, 0x60020005}, {L"CreateUpdateInstaller", 14, DISPATCH_METHOD, "", 'u', 0, 0x60020006},
	{L"UserLocale", 15, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60030001}, {L"UserLocale", 16, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60030001},
	{L"CreateUpdateServiceManager", 17, DISPATCH_METHOD, "", 'u', 0, 0x60040001}, {L"QueryHistory", 18, DISPATCH_METHOD, "sll", 'u', 0, 0x60040002}};

static const __attribute__((unused)) member searcher_members[] = {
	{L"CanAutomaticallyUpgradeService", 7, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020001},
	{L"CanAutomaticallyUpgradeService", 8, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60020001},
	{L"ClientApplicationID", 9, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020003}, {L"ClientApplicationID", 10, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60020003},
	{L"IncludePotentiallySupersededUpdates", 11, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020004},
	{L"IncludePotentiallySupersededUpdates", 12, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60020004},
	{L"ServerSelection", 13, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020007}, {L"ServerSelection", 14, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60020007},
	{L"BeginSearch", 15, DISPATCH_METHOD, "suv", 'u', 0, 0x60020008}, {L"EndSearch", 16, DISPATCH_METHOD, "u", 'u', 0, 0x60020009},
	{L"EscapeString", 17, DISPATCH_METHOD, "s", 's', 0, 0x6002000a}, {L"QueryHistory", 18, DISPATCH_METHOD, "ll", 'u', 0, 0x6002000b},
	{L"Search", 19, DISPATCH_METHOD, "s", 'u', 0, 0x6002000c}, {L"Online", 20, DISPATCH_PROPERTYGET, "", 'b', 0, 0x6002000d},
	{L"Online", 21, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x6002000d}, {L"GetTotalHistoryCount", 22, DISPATCH_METHOD, "", 'l', 0, 0x6002000e},
	{L"ServiceID", 23, DISPATCH_PROPERTYGET, "", 's', 0, 0x6002000f}, {L"ServiceID", 24, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x6002000f},
	{L"IgnoreDownloadPriority", 25, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60030001},
	{L"IgnoreDownloadPriority", 26, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60030001}, {L"SearchScope", 27, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60040001},
	{L"SearchScope", 28, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60040001}};

static const __attribute__((unused)) member downloader_members[] = {
	{L"ClientApplicationID", 7, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020001}, {L"ClientApplicationID", 8, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60020001},
	{L"IsForced", 9, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002}, {L"IsForced", 10, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60020002},
	{L"Priority", 11, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020003}, {L"Priority", 12, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60020003},
	{L"Updates", 13, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020004}, {L"Updates", 14, DISPATCH_PROPERTYPUT, "u", 0, 0, 0x60020004},
	{L"BeginDownload", 15, DISPATCH_METHOD, "uuv", 'u', 0, 0x60020005}, {L"Download", 16, DISPATCH_METHOD, "", 'u', 0, 0x60020006},
	{L"EndDownload", 17, DISPATCH_METHOD, "u", 'u', 0, 0x60020007}};

static const __attribute__((unused)) member installer_members[] = {
	{L"ClientApplicationID", 7, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020001}, {L"ClientApplicationID", 8, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60020001},
	{L"IsForced", 9, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002}, {L"IsForced", 10, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60020002},
	{L"ParentHwnd", 11, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020003}, {L"ParentHwnd", 12, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60020003},
	{L"ParentWindow", 13, DISPATCH_PROPERTYPUT, "u", 0, 0, 0x60020004}, {L"ParentWindow", 14, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020004},
	{L"Updates", 15, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020005}, {L"Updates", 16, DISPATCH_PROPERTYPUT, "u", 0, 0, 0x60020005},
	{L"BeginInstall", 17, DISPATCH_METHOD, "uuv", 'u', 0, 0x60020006}, {L"BeginUninstall", 18, DISPATCH_METHOD, "uuv", 'u', 0, 0x60020007},
	{L"EndInstall", 19, DISPATCH_METHOD, "u", 'u', 0, 0x60020008}, {L"EndUninstall", 20, DISPATCH_METHOD, "u", 'u', 0, 0x60020009},
	{L"Install", 21, DISPATCH_METHOD, "", 'u', 0, 0x6002000a}, {L"RunWizard", 22, DISPATCH_METHOD, "s", 'u', 1, 0x6002000b},
	{L"IsBusy", 23, DISPATCH_PROPERTYGET, "", 'b', 0, 0x6002000c}, {L"Uninstall", 24, DISPATCH_METHOD, "", 'u', 0, 0x6002000d},
	{L"AllowSourcePrompts", 25, DISPATCH_PROPERTYGET, "", 'b', 0, 0x6002000e}, {L"AllowSourcePrompts", 26, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x6002000e},
	{L"RebootRequiredBeforeInstallation", 27, DISPATCH_PROPERTYGET, "", 'b', 0, 0x6002000f},
	{L"ForceQuiet", 28, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60030001}, {L"ForceQuiet", 29, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60030001},
	{L"AttemptCloseAppsIfNecessary", 30, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60040001},
	{L"AttemptCloseAppsIfNecessary", 31, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60040001}, {L"Commit", 32, DISPATCH_METHOD, "l", 0, 0, 0x60040002}};

static const __attribute__((unused)) member automatic_members[] = {
	{L"DetectNow", 7, DISPATCH_METHOD, "", 0, 0, 0x60020001}, {L"Pause", 8, DISPATCH_METHOD, "", 0, 0, 0x60020002},
	{L"Resume", 9, DISPATCH_METHOD, "", 0, 0, 0x60020003}, {L"ShowSettingsDialog", 10, DISPATCH_METHOD, "", 0, 0, 0x60020004},
	{L"Settings", 11, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020005}, {L"ServiceEnabled", 12, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020006},
	{L"EnableService", 13, DISPATCH_METHOD, "", 0, 0, 0x60020007}, {L"Results", 14, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60030001}};

static const __attribute__((unused)) member automatic_results_members[] = {
	{L"LastSearchSuccessDate", 7, DISPATCH_PROPERTYGET, "", 'v', 0, 0x60020001},
	{L"LastInstallationSuccessDate", 8, DISPATCH_PROPERTYGET, "", 'v', 0, 0x60020002}};

static const __attribute__((unused)) member settings_members[] = {
	{L"NotificationLevel", 7, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020001}, {L"NotificationLevel", 8, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60020001},
	{L"ReadOnly", 9, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002}, {L"Required", 10, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020003},
	{L"ScheduledInstallationDay", 11, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020004},
	{L"ScheduledInstallationDay", 12, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60020004},
	{L"ScheduledInstallationTime", 13, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020005},
	{L"ScheduledInstallationTime", 14, DISPATCH_PROPERTYPUT, "l", 0, 0, 0x60020005}, {L"Refresh", 15, DISPATCH_METHOD, "", 0, 0, 0x60020006},
	{L"Save", 16, DISPATCH_METHOD, "", 0, 0, 0x60020007}, {L"IncludeRecommendedUpdates", 17, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60030001},
	{L"IncludeRecommendedUpdates", 18, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60030001}, {L"CheckPermission", 19, DISPATCH_METHOD, "ll", 'b', 0, 0x60030002},
	{L"NonAdministratorsElevated", 20, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60040001},
	{L"NonAdministratorsElevated", 21, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60040001},
	{L"FeaturedUpdatesEnabled", 22, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60040002},
	{L"FeaturedUpdatesEnabled", 23, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60040002}};

static const __attribute__((unused)) member manager_members[] = {
	{L"Services", 7, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020001}, {L"AddService", 8, DISPATCH_METHOD, "ss", 'u', 0, 0x60020002},
	{L"RegisterServiceWithAU", 9, DISPATCH_METHOD, "s", 0, 0, 0x60020003}, {L"RemoveService", 10, DISPATCH_METHOD, "s", 0, 0, 0x60020004},
	{L"UnregisterServiceWithAU", 11, DISPATCH_METHOD, "s", 0, 0, 0x60020005}, {L"AddScanPackageService", 12, DISPATCH_METHOD, "ssl", 'u', 1, 0x60020006},
	{L"SetOption", 13, DISPATCH_METHOD, "sv", 0, 0, 0x60010007}, {L"ClientApplicationID", 14, DISPATCH_PROPERTYGET, "", 's', 0, 0x60030001},
	{L"ClientApplicationID", 15, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60030001},
	{L"QueryServiceRegistration", 16, DISPATCH_METHOD, "s", 'u', 0, 0x60030002}, {L"AddService2", 17, DISPATCH_METHOD, "sls", 'u', 0, 0x60030003}};

static const __attribute__((unused)) member service_members[] = {
	{L"Name", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"ContentValidationCert", 8, DISPATCH_PROPERTYGET, "", 'v', 0, 0x60020001},
	{L"ExpirationDate", 9, DISPATCH_PROPERTYGET, "", 'd', 0, 0x60020002}, {L"IsManaged", 10, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020003},
	{L"IsRegisteredWithAU", 11, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020004}, {L"IssueDate", 12, DISPATCH_PROPERTYGET, "", 'd', 0, 0x60020005},
	{L"OffersWindowsUpdates", 13, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020006}, {L"RedirectUrls", 14, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020007},
	{L"ServiceID", 15, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020008}, {L"IsScanPackageService", 16, DISPATCH_PROPERTYGET, "", 'b', 0, 0x6002000a},
	{L"CanRegisterWithAU", 17, DISPATCH_PROPERTYGET, "", 'b', 0, 0x6002000b}, {L"ServiceUrl", 18, DISPATCH_PROPERTYGET, "", 's', 0, 0x6002000c},
	{L"SetupPrefix", 19, DISPATCH_PROPERTYGET, "", 's', 0, 0x6002000d}, {L"IsDefaultAUService", 20, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60030001}};

static const __attribute__((unused)) member registration_members[] = {
	{L"RegistrationState", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"ServiceID", 8, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020001},
	{L"IsPendingRegistrationWithAU", 9, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002}, {L"Service", 10, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020003}};

static const __attribute__((unused)) member updates_members[] = {
	{L"Item", 7, DISPATCH_PROPERTYGET, "l", 'u'}, {L"Item", 8, DISPATCH_PROPERTYPUT, "lu", 0}, {L"_NewEnum", 9, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Count", 10, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020001}, {L"ReadOnly", 11, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002},
	{L"Add", 12, DISPATCH_METHOD, "u", 'l', 0, 0x60020003}, {L"Clear", 13, DISPATCH_METHOD, "", 0, 0, 0x60020004},
	{L"Copy", 14, DISPATCH_METHOD, "", 'u', 0, 0x60020005}, {L"Insert", 15, DISPATCH_METHOD, "lu", 0, 0, 0x60020006},
	{L"RemoveAt", 16, DISPATCH_METHOD, "l", 0, 0, 0x60020007}};

static const __attribute__((unused)) member strings_members[] = {
	{L"Item", 7, DISPATCH_PROPERTYGET, "l", 's'}, {L"Item", 8, DISPATCH_PROPERTYPUT, "ls", 0}, {L"_NewEnum", 9, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Count", 10, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020001}, {L"ReadOnly", 11, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002},
	{L"Add", 12, DISPATCH_METHOD, "s", 'l', 0, 0x60020003}, {L"Clear", 13, DISPATCH_METHOD, "", 0, 0, 0x60020004},
	{L"Copy", 14, DISPATCH_METHOD, "", 'u', 0, 0x60020005}, {L"Insert", 15, DISPATCH_METHOD, "ls", 0, 0, 0x60020006},
	{L"RemoveAt", 16, DISPATCH_METHOD, "l", 0, 0, 0x60020007}};

static const __attribute__((unused)) member fixed_members[] = {
	{L"Item", 7, DISPATCH_PROPERTYGET, "l", 'u'}, {L"_NewEnum", 8, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Count", 9, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020001}};

static const __attribute__((unused)) member search_result_members[] = {
	{L"ResultCode", 7, DISPATCH_PROPERTYGET, "", 'l', 0, 0x60020001}, {L"RootCategories", 8, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020002},
	{L"Updates", 9, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020003}, {L"Warnings", 10, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020004}};

static const __attribute__((unused)) member search_job_members[] = {
	{L"AsyncState", 7, DISPATCH_PROPERTYGET, "", 'v', 0, 0x60020001}, {L"IsCompleted", 8, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002},
	{L"CleanUp", 9, DISPATCH_METHOD, "", 0, 0, 0x60020003}, {L"RequestAbort", 10, DISPATCH_METHOD, "", 0, 0, 0x60020004}};

static const __attribute__((unused)) member proxy_members[] = {
	{L"Address", 7, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020001}, {L"Address", 8, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60020001},
	{L"BypassList", 9, DISPATCH_PROPERTYGET, "", 'u', 0, 0x60020002}, {L"BypassList", 10, DISPATCH_PROPERTYPUT, "u", 0, 0, 0x60020002},
	{L"BypassProxyOnLocal", 11, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020003}, {L"BypassProxyOnLocal", 12, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60020003},
	{L"ReadOnly", 13, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020004}, {L"UserName", 14, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020005},
	{L"UserName", 15, DISPATCH_PROPERTYPUT, "s", 0, 0, 0x60020005}, {L"SetPassword", 16, DISPATCH_METHOD, "s", 0, 0, 0x60020006},
	{L"PromptForCredentials", 17, DISPATCH_METHOD, "us", 0, 0, 0x60020007},
	{L"PromptForCredentialsFromHwnd", 18, DISPATCH_METHOD, "ls", 0, 0, 0x60020008}, {L"AutoDetect", 19, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020009},
	{L"AutoDetect", 20, DISPATCH_PROPERTYPUT, "b", 0, 0, 0x60020009}};

static const __attribute__((unused)) member system_members[] = {
	{L"OemHardwareSupportLink", 7, DISPATCH_PROPERTYGET, "", 's', 0, 0x60020001}, {L"RebootRequired", 8, DISPATCH_PROPERTYGET, "", 'b', 0, 0x60020002}};

static const __attribute__((unused)) member agent_members[] = {
	{L"GetInfo", 7, DISPATCH_METHOD, "v", 'v', 0, 0x60020001}};

#endif
