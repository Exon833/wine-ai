/*
 * Azure AD (Microsoft Entra ID) web account provider engine
 *
 * Copyright 2026 wine-ai contributors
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

#ifndef __WINE_WEB_CORE_AAD_H
#define __WINE_WEB_CORE_AAD_H

#include <windef.h>
#include <winbase.h>

/* The engine (aad.c) talks OAuth 2.0 to Microsoft Entra ID; the WinRT objects
 * (main.c and friends) only translate to and from these structures.
 * Never TRACE tokens, codes or secrets: only their length. */

/* Returned in aad_result.error when a silent request needs the user. */
#define AAD_E_INTERACTION_REQUIRED  MAKE_HRESULT( SEVERITY_ERROR, FACILITY_ITF, 0x200 )
/* Returned when the user closed the sign-in window. */
#define AAD_E_USER_CANCEL           HRESULT_FROM_WIN32( ERROR_CANCELLED )

struct aad_param
{
    WCHAR *name;
    WCHAR *value;
};

struct aad_request
{
    const WCHAR *authority;      /* e.g. L"https://login.microsoftonline.com/organizations" or a tenant URL */
    const WCHAR *client_id;
    const WCHAR *scope;          /* space separated, may be NULL */
    const WCHAR *account_id;     /* aad_result.account_id of an earlier sign-in, or NULL */
    const struct aad_param *params;   /* WebTokenRequest.Properties, passed through */
    UINT32 param_count;
    HWND parent;                 /* owner of the sign-in window, may be NULL */
    BOOL interactive;            /* FALSE: never show UI */
    BOOL force_prompt;           /* WebTokenRequestPromptType_ForceAuthentication */
};

struct aad_result
{
    HRESULT error;               /* S_OK, AAD_E_INTERACTION_REQUIRED, AAD_E_USER_CANCEL or another failure */
    UINT32 provider_error;       /* WebProviderError.ErrorCode when error is a failure */
    WCHAR *error_message;        /* WebProviderError.ErrorMessage, may be NULL */
    WCHAR *access_token;         /* WebTokenResponse.Token */
    WCHAR *account_id;           /* WebAccount.Id: stable "<object id>.<tenant id>" */
    WCHAR *user_name;            /* WebAccount.UserName */
    struct aad_param *props;     /* WebTokenResponse.Properties */
    UINT32 prop_count;
};

struct aad_account
{
    WCHAR *account_id;
    WCHAR *user_name;
    WCHAR *authority;
};

/* Blocking; callers run it on a worker thread (the sign-in window runs its own message loop). */
extern HRESULT aad_acquire_token( const struct aad_request *request, struct aad_result *result );
extern void aad_free_result( struct aad_result *result );
/* Accounts that have a cached sign-in. */
extern HRESULT aad_enum_accounts( struct aad_account **accounts, UINT32 *count );
extern void aad_free_accounts( struct aad_account *accounts, UINT32 count );
extern HRESULT aad_sign_out( const WCHAR *account_id );

#endif /* __WINE_WEB_CORE_AAD_H */
