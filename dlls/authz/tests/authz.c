/*
 * Unit tests for authz
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "sddl.h"
#include "authz.h"
#include "wine/test.h"

static PSECURITY_DESCRIPTOR make_sd(const WCHAR *sddl)
{
    PSECURITY_DESCRIPTOR sd;
    BOOL ret = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL);
    ok(ret, "failed to convert %s, error %lu\n", wine_dbgstr_w(sddl), GetLastError());
    return sd;
}

static void check_access(AUTHZ_CLIENT_CONTEXT_HANDLE ctx, PSECURITY_DESCRIPTOR sd, PSECURITY_DESCRIPTOR *opt,
                         DWORD opt_count, ACCESS_MASK desired, ACCESS_MASK expect, DWORD expect_error, int line)
{
    AUTHZ_ACCESS_REQUEST request = {desired};
    ACCESS_MASK granted = 0xdeadbeef;
    DWORD error = 0xdeadbeef;
    AUTHZ_ACCESS_REPLY reply = {1, &granted, NULL, &error};
    BOOL ret;

    ret = AuthzAccessCheck(0, ctx, &request, NULL, sd, opt, opt_count, &reply, NULL);
    ok_(__FILE__, line)(ret, "AuthzAccessCheck failed, error %lu\n", GetLastError());
    ok_(__FILE__, line)(granted == expect, "got granted %#lx, expected %#lx\n", granted, expect);
    ok_(__FILE__, line)(error == expect_error, "got error %lu, expected %lu\n", error, expect_error);
}

START_TEST(authz)
{
    PSECURITY_DESCRIPTOR everyone_read, everyone_write, user_read, no_group;
    AUTHZ_RESOURCE_MANAGER_HANDLE rm;
    AUTHZ_CLIENT_CONTEXT_HANDLE ctx, ctx2;
    SID_AND_ATTRIBUTES add;
    BYTE everyone[SECURITY_MAX_SID_SIZE];
    BYTE buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    PSID sid;
    LUID luid = {0};
    HANDLE token;
    DWORD size;
    BOOL ret;

    ret = AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, NULL, NULL, NULL, L"test", &rm);
    ok(ret, "AuthzInitializeResourceManager failed, error %lu\n", GetLastError());

    everyone_read = make_sd(L"O:S-1-5-21-1-2-3-999G:S-1-5-21-1-2-3-999D:(A;;0x1;;;WD)");
    everyone_write = make_sd(L"O:S-1-5-21-1-2-3-999G:S-1-5-21-1-2-3-999D:(A;;0x2;;;WD)");
    user_read = make_sd(L"O:S-1-5-21-1-2-3-999G:S-1-5-21-1-2-3-999D:(A;;0x1;;;S-1-5-21-1-2-3-1000)");

    /* context from the process token */
    ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &token);
    ok(ret, "OpenProcessToken failed, error %lu\n", GetLastError());
    ret = AuthzInitializeContextFromToken(0, token, rm, NULL, luid, NULL, &ctx);
    ok(ret, "AuthzInitializeContextFromToken failed, error %lu\n", GetLastError());
    CloseHandle(token);

    check_access(ctx, everyone_read, NULL, 0, 0x1, 0x1, ERROR_SUCCESS, __LINE__);
    check_access(ctx, everyone_read, NULL, 0, 0x2, 0, ERROR_ACCESS_DENIED, __LINE__);
    check_access(ctx, everyone_read, NULL, 0, MAXIMUM_ALLOWED, 0x1, ERROR_SUCCESS, __LINE__);
    check_access(ctx, everyone_read, &everyone_write, 1, 0x3, 0x3, ERROR_SUCCESS, __LINE__);

    size = 0;
    SetLastError(0xdeadbeef);
    ret = AuthzGetInformationFromContext(ctx, AuthzContextInfoUserSid, 0, &size, NULL);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got %d, error %lu\n", ret, GetLastError());
    ok(size > sizeof(TOKEN_USER) && size <= sizeof(buffer), "got size %lu\n", size);
    ret = AuthzFreeContext(ctx);
    ok(ret, "AuthzFreeContext failed, error %lu\n", GetLastError());

    /* context holding nothing but an arbitrary SID */
    ConvertStringSidToSidW(L"S-1-5-21-1-2-3-1000", &sid);
    ret = AuthzInitializeContextFromSid(AUTHZ_SKIP_TOKEN_GROUPS, sid, rm, NULL, luid, NULL, &ctx);
    ok(ret, "AuthzInitializeContextFromSid failed, error %lu\n", GetLastError());
    ret = AuthzGetInformationFromContext(ctx, AuthzContextInfoUserSid, sizeof(buffer), &size, buffer);
    ok(ret, "AuthzGetInformationFromContext failed, error %lu\n", GetLastError());
    ok(EqualSid(user->User.Sid, sid), "wrong user SID\n");

    check_access(ctx, user_read, NULL, 0, 0x1, 0x1, ERROR_SUCCESS, __LINE__);
    check_access(ctx, everyone_read, NULL, 0, 0x1, 0, ERROR_ACCESS_DENIED, __LINE__);

    size = sizeof(everyone);
    CreateWellKnownSid(WinWorldSid, NULL, everyone, &size);
    add.Sid = everyone;
    add.Attributes = SE_GROUP_ENABLED;
    ret = AuthzAddSidsToContext(ctx, &add, 1, NULL, 0, &ctx2);
    ok(ret, "AuthzAddSidsToContext failed, error %lu\n", GetLastError());
    check_access(ctx2, everyone_read, NULL, 0, 0x1, 0x1, ERROR_SUCCESS, __LINE__);

    AuthzFreeContext(ctx2);
    AuthzFreeContext(ctx);

    /* without AUTHZ_SKIP_TOKEN_GROUPS the context gets group memberships; no group in the SD is fine */
    ret = AuthzInitializeContextFromSid(0, sid, rm, NULL, luid, NULL, &ctx);
    ok(ret, "AuthzInitializeContextFromSid failed, error %lu\n", GetLastError());
    no_group = make_sd(L"O:S-1-5-21-1-2-3-999D:(A;;0x1;;;WD)");
    check_access(ctx, no_group, NULL, 0, 0x1, 0x1, ERROR_SUCCESS, __LINE__);
    AuthzFreeContext(ctx);
    LocalFree(no_group);
    LocalFree(sid);
    LocalFree(user_read);
    LocalFree(everyone_write);
    LocalFree(everyone_read);
    ret = AuthzFreeResourceManager(rm);
    ok(ret, "AuthzFreeResourceManager failed, error %lu\n", GetLastError());
}
