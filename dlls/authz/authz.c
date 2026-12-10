/*
 * AUTHZ Implementation
 *
 * Copyright 2009 Austin English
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

#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wine/debug.h"

#include "authz.h"

WINE_DEFAULT_DEBUG_CHANNEL(authz);

struct resource_manager
{
    DWORD flags;
};

struct context
{
    HANDLE token;    /* impersonation token used for access checks */
    LARGE_INTEGER expire;
    LUID id;
};

static void *token_info( HANDLE token, TOKEN_INFORMATION_CLASS class )
{
    DWORD size = 0;
    void *ret;

    GetTokenInformation( token, class, NULL, 0, &size );
    if (!(ret = malloc( size ))) return NULL;
    if (GetTokenInformation( token, class, ret, size, &size )) return ret;
    free( ret );
    return NULL;
}

static HANDLE dup_token( HANDLE token )
{
    HANDLE ret;

    if (!DuplicateTokenEx( token, TOKEN_QUERY | TOKEN_DUPLICATE, NULL, SecurityImpersonation, TokenImpersonation, &ret ))
        return NULL;
    return ret;
}

/* groups must not be empty, the first group becomes the primary group */
static HANDLE build_token( TOKEN_USER *user, TOKEN_GROUPS *groups, TOKEN_PRIVILEGES *privs )
{
    SECURITY_QUALITY_OF_SERVICE qos = {sizeof(qos), SecurityImpersonation, SECURITY_STATIC_TRACKING, FALSE};
    OBJECT_ATTRIBUTES attr = {sizeof(attr)};
    TOKEN_OWNER owner = {user->User.Sid};
    TOKEN_PRIMARY_GROUP group = {groups->Groups[0].Sid};
    TOKEN_SOURCE source = {"Authz"};
    LARGE_INTEGER expire = {{0}};
    NTSTATUS status;
    HANDLE ret;
    LUID id;

    attr.SecurityQualityOfService = &qos;
    AllocateLocallyUniqueId( &id );
    status = NtCreateToken( &ret, TOKEN_QUERY | TOKEN_DUPLICATE, &attr, TokenImpersonation, &id, &expire,
                            user, groups, privs, &owner, &group, NULL, &source );
    if (!status) return ret;
    WARN( "NtCreateToken failed %#lx\n", status );
    SetLastError( RtlNtStatusToDosError( status ));
    return NULL;
}

/* takes ownership of token; a NULL token means its creation failed and set the last error */
static BOOL new_context( HANDLE token, LARGE_INTEGER *expire, LUID id, AUTHZ_CLIENT_CONTEXT_HANDLE *ret )
{
    struct context *ctx;

    if (!token) return FALSE;
    if (!(ctx = malloc( sizeof(*ctx) )))
    {
        CloseHandle( token );
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        return FALSE;
    }
    ctx->token = token;
    ctx->expire.QuadPart = expire ? expire->QuadPart : 0;
    ctx->id = id;
    *ret = (AUTHZ_CLIENT_CONTEXT_HANDLE)ctx;
    TRACE( "-> %p\n", ctx );
    return TRUE;
}

static ACL *get_dacl( PSECURITY_DESCRIPTOR sd )
{
    BOOL present = FALSE, defaulted;
    ACL *dacl = NULL;

    GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted );
    return present ? dacl : NULL;
}

/***********************************************************************
 *              AuthzInitializeResourceManager (AUTHZ.@)
 */
BOOL WINAPI AuthzInitializeResourceManager(DWORD flags, PFN_AUTHZ_DYNAMIC_ACCESS_CHECK access_checker,
        PFN_AUTHZ_COMPUTE_DYNAMIC_GROUPS compute_dyn_groups, PFN_AUTHZ_FREE_DYNAMIC_GROUPS free_dyn_groups,
        const WCHAR *managername, AUTHZ_RESOURCE_MANAGER_HANDLE *handle )
{
    struct resource_manager *rm;

    TRACE("(0x%lx,%p,%p,%p,%s,%p)\n", flags, access_checker,
        compute_dyn_groups, free_dyn_groups,
        debugstr_w(managername), handle);

    /* auditing, impersonation and central access policy flags have no effect here */
    if (access_checker || compute_dyn_groups) FIXME("callbacks are ignored\n");
    if (!handle)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!(rm = malloc(sizeof(*rm))))
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    rm->flags = flags;
    *handle = (AUTHZ_RESOURCE_MANAGER_HANDLE)rm;
    TRACE("-> %p\n", rm);
    return TRUE;
}

/***********************************************************************
 *              AuthzFreeResourceManager (AUTHZ.@)
 */
BOOL WINAPI AuthzFreeResourceManager(AUTHZ_RESOURCE_MANAGER_HANDLE handle)
{
    TRACE("%p\n", handle);

    if (!handle)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    free(handle);
    return TRUE;
}

/***********************************************************************
 *              AuthzInstallSecurityEventSource (AUTHZ.@)
 */
BOOL WINAPI AuthzInstallSecurityEventSource(DWORD flags, AUTHZ_SOURCE_SCHEMA_REGISTRATION *registration)
{
    FIXME("(0x%lx,%p): stub\n", flags, registration);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}


/***********************************************************************
 *              AuthzAccessCheck (AUTHZ.@)
 */
BOOL WINAPI AuthzAccessCheck(DWORD flags, AUTHZ_CLIENT_CONTEXT_HANDLE client_context,
        AUTHZ_ACCESS_REQUEST *request, AUTHZ_AUDIT_EVENT_HANDLE audit_event,
        PSECURITY_DESCRIPTOR security, PSECURITY_DESCRIPTOR *optional_security,
        DWORD optional_security_count, AUTHZ_ACCESS_REPLY *reply,
        AUTHZ_ACCESS_CHECK_RESULTS_HANDLE *access_check_result)
{
    /* shortcut: authz has no generic mapping, so only GENERIC_ALL in ACEs grants anything */
    GENERIC_MAPPING mapping = {0, 0, 0, STANDARD_RIGHTS_ALL | SPECIFIC_RIGHTS_ALL};
    struct context *ctx = (struct context *)client_context;
    DWORD i, j, size, granted = 0, err = ERROR_SUCCESS, privs_len;
    PRIVILEGE_SET privs[4];
    SECURITY_DESCRIPTOR sd;
    BOOL present, defaulted, status = FALSE, ret;
    ACL *dacl, *acl = NULL, *d;
    PSID owner, group;
    ACE_HEADER *ace;

    TRACE("(0x%lx,%p,%p,%p,%p,%p,0x%lx,%p,%p)\n", flags, client_context,
            request, audit_event, security, optional_security,
            optional_security_count, reply, access_check_result);

    /* the security descriptor must hold owner and DACL information */
    if (!ctx || !request || !reply || !security
            || !GetSecurityDescriptorOwner(security, &owner, &defaulted) || !owner
            || !GetSecurityDescriptorGroup(security, &group, &defaulted)
            || !GetSecurityDescriptorDacl(security, &present, &dacl, &defaulted) || !present)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    TRACE("desired %#lx, %lu results\n", request->DesiredAccess, reply->ResultListLength);
    if (request->ObjectTypeListLength || request->PrincipalSelfSid)
        FIXME("object type list and principal self SID are ignored\n");

    /* the object's DACL is the concatenation of all DACLs, a NULL primary DACL grants everything */
    if (dacl && optional_security_count)
    {
        for (i = 0, size = dacl->AclSize; i < optional_security_count; i++)
            if ((d = get_dacl(optional_security[i]))) size += d->AclSize;
        if (!(acl = malloc(size)))
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        InitializeAcl(acl, size, ACL_REVISION);
        for (i = 0; i <= optional_security_count; i++)
        {
            d = i ? get_dacl(optional_security[i - 1]) : dacl;
            for (j = 0; d && j < d->AceCount; j++)
                if (GetAce(d, j, (void **)&ace)) AddAce(acl, d->AclRevision, MAXDWORD, ace, ace->AceSize);
        }
        dacl = acl;
    }

    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorOwner(&sd, owner, FALSE);
    /* Wine's access check requires a group, authz does not */
    SetSecurityDescriptorGroup(&sd, group ? group : owner, FALSE);
    SetSecurityDescriptorDacl(&sd, TRUE, dacl, FALSE);

    privs_len = sizeof(privs);
    ret = AccessCheck(&sd, ctx->token, request->DesiredAccess, &mapping, privs, &privs_len, &granted, &status);
    if (ret && !status)
    {
        err = GetLastError();
        granted = 0;
    }
    free(acl);
    if (!ret)
    {
        WARN("AccessCheck failed %lu\n", GetLastError());
        return FALSE;
    }
    TRACE("granted %#lx, error %lu\n", granted, err);

    /* shortcut: no object type support, every result gets the whole-object answer */
    for (i = 0; i < reply->ResultListLength; i++)
    {
        reply->GrantedAccessMask[i] = granted;
        if (reply->Error) reply->Error[i] = err;
        if (reply->SaclEvaluationResults) reply->SaclEvaluationResults[i] = 0;
    }
    if (access_check_result)
    {
        FIXME("result caching not supported\n");
        *access_check_result = NULL;
    }
    return TRUE;
}

/***********************************************************************
 *              AuthzFreeHandle (AUTHZ.@)
 */
BOOL WINAPI AuthzFreeHandle(AUTHZ_ACCESS_CHECK_RESULTS_HANDLE handle)
{
    TRACE("(%p)\n", handle);
    /* AuthzAccessCheck never hands out a results handle */
    return TRUE;
}

/***********************************************************************
 *              AuthzFreeContext (AUTHZ.@)
 */
BOOL WINAPI AuthzFreeContext(AUTHZ_CLIENT_CONTEXT_HANDLE client_context)
{
    struct context *ctx = (struct context *)client_context;

    TRACE("(%p)\n", client_context);

    if (!ctx)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    CloseHandle(ctx->token);
    free(ctx);
    return TRUE;
}

/***********************************************************************
 *              AuthzInitializeContextFromSid (AUTHZ.@)
 */
BOOL WINAPI AuthzInitializeContextFromSid(DWORD flags, PSID sid,
        AUTHZ_RESOURCE_MANAGER_HANDLE resource_manager, LARGE_INTEGER *expire_time,
        LUID id, void *dynamic_group, AUTHZ_CLIENT_CONTEXT_HANDLE *client_context)
{
    TOKEN_USER user = {{sid, 0}};
    TOKEN_GROUPS only = {1, {{sid, SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED}}};
    TOKEN_GROUPS *groups = NULL;
    TOKEN_PRIVILEGES none = {0}, *privs = NULL;
    HANDLE process, token;

    TRACE("(0x%lx,%p,%p,%p,%08lx:%08lx,%p,%p)\n", flags, sid, resource_manager,
            expire_time, id.HighPart, id.LowPart, dynamic_group, client_context);

    if (!sid || !IsValidSid(sid) || !client_context)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &process)) return FALSE;

    /* shortcut: no account database, every account gets the groups of Wine's single local user;
     * with AUTHZ_SKIP_TOKEN_GROUPS the user SID doubles as the only (primary) group */
    if (!(flags & AUTHZ_SKIP_TOKEN_GROUPS)) groups = token_info(process, TokenGroups);
    if (flags & AUTHZ_COMPUTE_PRIVILEGES) privs = token_info(process, TokenPrivileges);
    token = build_token(&user, groups && groups->GroupCount ? groups : &only, privs ? privs : &none);
    free(groups);
    free(privs);
    CloseHandle(process);
    return new_context(token, expire_time, id, client_context);
}

/***********************************************************************
 *              AuthzInitializeContextFromToken (AUTHZ.@)
 */
BOOL WINAPI AuthzInitializeContextFromToken(DWORD flags, HANDLE token_handle,
        AUTHZ_RESOURCE_MANAGER_HANDLE resource_manager, LARGE_INTEGER *expire_time,
        LUID id, void *dynamic_group, AUTHZ_CLIENT_CONTEXT_HANDLE *client_context)
{
    TRACE("(0x%lx,%p,%p,%p,%08lx:%08lx,%p,%p)\n", flags, token_handle, resource_manager,
            expire_time, id.HighPart, id.LowPart, dynamic_group, client_context);

    if (!client_context)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return new_context(dup_token(token_handle), expire_time, id, client_context);
}

/***********************************************************************
 *              AuthzInitializeContextFromAuthzContext (AUTHZ.@)
 */
BOOL WINAPI AuthzInitializeContextFromAuthzContext(DWORD flags, AUTHZ_CLIENT_CONTEXT_HANDLE client_context,
        LARGE_INTEGER *expire_time, LUID id, void *dynamic_group, AUTHZ_CLIENT_CONTEXT_HANDLE *new_client_context)
{
    struct context *ctx = (struct context *)client_context;

    TRACE("(0x%lx,%p,%p,%08lx:%08lx,%p,%p)\n", flags, client_context, expire_time,
            id.HighPart, id.LowPart, dynamic_group, new_client_context);

    if (!ctx || !new_client_context)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return new_context(dup_token(ctx->token), expire_time, id, new_client_context);
}

/***********************************************************************
 *              AuthzAddSidsToContext (AUTHZ.@)
 */
BOOL WINAPI AuthzAddSidsToContext(AUTHZ_CLIENT_CONTEXT_HANDLE client_context, SID_AND_ATTRIBUTES *sids,
        DWORD sid_count, SID_AND_ATTRIBUTES *restricted_sids, DWORD restricted_sid_count,
        AUTHZ_CLIENT_CONTEXT_HANDLE *new_client_context)
{
    struct context *ctx = (struct context *)client_context;
    TOKEN_GROUPS *groups, *all = NULL;
    TOKEN_PRIVILEGES *privs;
    TOKEN_USER *user;
    HANDLE token = NULL;

    TRACE("(%p,%p,%lu,%p,%lu,%p)\n", client_context, sids, sid_count,
            restricted_sids, restricted_sid_count, new_client_context);

    if (!ctx || !new_client_context || (sid_count && !sids))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    /* shortcut: Wine tokens cannot carry restricting SIDs */
    if (restricted_sid_count) FIXME("restricted SIDs are ignored\n");

    user = token_info(ctx->token, TokenUser);
    groups = token_info(ctx->token, TokenGroups);
    privs = token_info(ctx->token, TokenPrivileges);
    if (user && groups && privs && (all = malloc(offsetof(TOKEN_GROUPS, Groups[groups->GroupCount + sid_count]))))
    {
        all->GroupCount = groups->GroupCount + sid_count;
        memcpy(all->Groups, groups->Groups, groups->GroupCount * sizeof(*sids));
        if (sid_count) memcpy(all->Groups + groups->GroupCount, sids, sid_count * sizeof(*sids));
        token = build_token(user, all, privs);
    }
    else SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    free(all);
    free(user);
    free(groups);
    free(privs);
    return new_context(token, &ctx->expire, ctx->id, new_client_context);
}

/***********************************************************************
 *              AuthzGetInformationFromContext (AUTHZ.@)
 */
BOOL WINAPI AuthzGetInformationFromContext(AUTHZ_CLIENT_CONTEXT_HANDLE client_context,
        AUTHZ_CONTEXT_INFORMATION_CLASS info_class, DWORD size, DWORD *required, void *buffer)
{
    struct context *ctx = (struct context *)client_context;
    const void *data;
    DWORD len;

    TRACE("(%p,%d,%lu,%p,%p)\n", client_context, info_class, size, required, buffer);

    if (!ctx || !required)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    switch (info_class)
    {
    case AuthzContextInfoUserSid:
        return GetTokenInformation(ctx->token, TokenUser, buffer, size, required);
    case AuthzContextInfoGroupsSids:
        return GetTokenInformation(ctx->token, TokenGroups, buffer, size, required);
    case AuthzContextInfoRestrictedSids:
        return GetTokenInformation(ctx->token, TokenRestrictedSids, buffer, size, required);
    case AuthzContextInfoPrivileges:
        return GetTokenInformation(ctx->token, TokenPrivileges, buffer, size, required);
    case AuthzContextInfoExpirationTime:
        data = &ctx->expire;
        len = sizeof(ctx->expire);
        break;
    case AuthzContextInfoIdentifier:
        data = &ctx->id;
        len = sizeof(ctx->id);
        break;
    default:
        FIXME("unsupported class %d\n", info_class);
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *required = len;
    if (size < len)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buffer, data, len);
    return TRUE;
}
