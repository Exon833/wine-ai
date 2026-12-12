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

/* OAuth 2.0 authorization code flow with PKCE (RFC 7636) and the refresh token
 * grant against the Microsoft identity platform, as documented on
 * learn.microsoft.com (v2-oauth2-auth-code-flow, id-token-claims-reference). */

#include <stdarg.h>
#include <stdlib.h>
#include <time.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winreg.h"
#include "winhttp.h"
#include "bcrypt.h"
#include "wincrypt.h"
#include "ole2.h"
#include "ocidl.h"
#include "docobj.h"
#include "atlbase.h"
/* main.c defines the common GUIDs, so libuuid cannot be linked: define only the WebBrowser ones */
#include "initguid.h"
#include "exdisp.h"
#include "exdispid.h"

#include "aad.h"
#include "unixlib.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(webauth);

#define ACCOUNTS_KEY L"Software\\Wine\\WebAuth\\Accounts"

struct context
{
    const struct aad_request *request;
    const WCHAR *host;           /* one of the allowed sign-in hosts */
    WCHAR tenant[128];           /* organizations, common, a tenant id or a domain */
    const WCHAR *resource;       /* v1 endpoint when the request has a "resource" parameter */
    WCHAR *scope;                /* v2 scope, with the OpenID Connect scopes added */
    WCHAR redirect_uri[257];     /* Entra allows 256 characters */
    WCHAR *account_id;           /* cached account used by a silent request */
};

struct buffer
{
    WCHAR *data;
    size_t len, size;
    BOOL failed;
};

static void free_secret( WCHAR *str )
{
    if (!str) return;
    SecureZeroMemory( str, wcslen( str ) * sizeof(WCHAR) );
    free( str );
}

static void buffer_append( struct buffer *buffer, const WCHAR *str, size_t len )
{
    WCHAR *data;

    if (buffer->failed) return;
    if (buffer->len + len + 1 > buffer->size)
    {
        size_t size = max( buffer->size * 2, buffer->len + len + 256 );
        /* the old block may hold secrets: copy and wipe it instead of realloc() */
        if (!(data = malloc( size * sizeof(WCHAR) ))) { buffer->failed = TRUE; return; }
        if (buffer->data) memcpy( data, buffer->data, buffer->len * sizeof(WCHAR) );
        free_secret( buffer->data );
        buffer->data = data;
        buffer->size = size;
    }
    memcpy( buffer->data + buffer->len, str, len * sizeof(WCHAR) );
    buffer->len += len;
    buffer->data[buffer->len] = 0;
}

static void buffer_add( struct buffer *buffer, const WCHAR *str )
{
    buffer_append( buffer, str, wcslen( str ) );
}

/* Returns the buffer's string, or NULL when an allocation failed. */
static WCHAR *buffer_detach( struct buffer *buffer )
{
    if (!buffer->failed) return buffer->data;
    free_secret( buffer->data );
    return NULL;
}

static char *utf8_from_wide( const WCHAR *str )
{
    int len = WideCharToMultiByte( CP_UTF8, 0, str, -1, NULL, 0, NULL, NULL );
    char *ret;

    if (!len || !(ret = malloc( len ))) return NULL;
    WideCharToMultiByte( CP_UTF8, 0, str, -1, ret, len, NULL, NULL );
    return ret;
}

static WCHAR *wide_from_utf8( const char *str, int size )
{
    int len = MultiByteToWideChar( CP_UTF8, 0, str, size, NULL, 0 );
    WCHAR *ret;

    if (!(ret = malloc( (len + 1) * sizeof(WCHAR) ))) return NULL;
    MultiByteToWideChar( CP_UTF8, 0, str, size, ret, len );
    ret[len] = 0;
    return ret;
}

static int hex_value( WCHAR c )
{
    if (c >= '0' && c <= '9') return c - '0';
    if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') return (c | 0x20) - 'a' + 10;
    return -1;
}

static void free_secret_utf8( char *str )
{
    if (!str) return;
    SecureZeroMemory( str, strlen( str ) );
    free( str );
}

/* Appends "name=value" with value form-urlencoded (RFC 3986 unreserved characters kept). */
static void buffer_add_param( struct buffer *buffer, const WCHAR *name, const WCHAR *value )
{
    char *utf8 = utf8_from_wide( value ), *p;
    WCHAR escaped[4];

    if (!utf8) { buffer->failed = TRUE; return; }
    if (buffer->len && buffer->data[buffer->len - 1] != '?') buffer_add( buffer, L"&" );
    buffer_add( buffer, name );
    buffer_add( buffer, L"=" );
    for (p = utf8; *p; p++)
    {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr( "-._~", *p ))
            buffer_append( buffer, (WCHAR[]){ *p }, 1 );
        else
        {
            swprintf( escaped, ARRAY_SIZE(escaped), L"%%%02X", (unsigned char)*p );
            buffer_append( buffer, escaped, 3 );
        }
    }
    free_secret_utf8( utf8 );
}

static WCHAR *base64url_encode( const BYTE *data, DWORD size )
{
    DWORD len = 0;
    WCHAR *ret, *p;

    if (!CryptBinaryToStringW( data, size, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, NULL, &len )) return NULL;
    if (!(ret = malloc( len * sizeof(WCHAR) ))) return NULL;
    CryptBinaryToStringW( data, size, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, ret, &len );
    for (p = ret; *p; p++)
    {
        if (*p == '+') *p = '-';
        else if (*p == '/') *p = '_';
        else if (*p == '=') { *p = 0; break; }
    }
    return ret;
}

/* Decodes base64url text into a NUL-terminated byte string. */
static char *base64url_decode( const WCHAR *str, size_t len )
{
    WCHAR *copy;
    char *ret = NULL;
    DWORD i, size = 0;

    if (!(copy = malloc( (len + 3) * sizeof(WCHAR) ))) return NULL;
    for (i = 0; i < len; i++) copy[i] = str[i] == '-' ? '+' : str[i] == '_' ? '/' : str[i];
    while (i % 4) copy[i++] = '=';
    if (CryptStringToBinaryW( copy, i, CRYPT_STRING_BASE64, NULL, &size, NULL, NULL )
        && (ret = malloc( size + 1 )))
    {
        CryptStringToBinaryW( copy, i, CRYPT_STRING_BASE64, (BYTE *)ret, &size, NULL, NULL );
        ret[size] = 0;
    }
    free( copy );
    return ret;
}

static WCHAR *random_base64url( DWORD size )
{
    BYTE data[32];
    WCHAR *ret;

    if (size > sizeof(data) || BCryptGenRandom( NULL, data, size, BCRYPT_USE_SYSTEM_PREFERRED_RNG )) return NULL;
    ret = base64url_encode( data, size );
    SecureZeroMemory( data, sizeof(data) );
    return ret;
}

/* RFC 7636 section 4.2: code_challenge = BASE64URL(SHA256(ASCII(code_verifier))). */
static WCHAR *pkce_challenge( const WCHAR *verifier )
{
    char *ascii = utf8_from_wide( verifier );
    BYTE hash[32];
    WCHAR *ret = NULL;

    if (ascii && !BCryptHash( BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (UCHAR *)ascii, strlen( ascii ), hash, sizeof(hash) ))
        ret = base64url_encode( hash, sizeof(hash) );
    free_secret_utf8( ascii );
    return ret;
}

/* Small JSON reader: finds a member of the top-level object.  Strings are
 * unescaped, numbers and literals are returned as text, an array yields its
 * first element and an object yields NULL. */
static const WCHAR *json_skip_space( const WCHAR *p )
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const WCHAR *json_skip_string( const WCHAR *p )
{
    for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
    return *p ? p + 1 : NULL;
}

/* Returns the ',' or closing bracket that ends the value at p. */
static const WCHAR *json_skip_value( const WCHAR *p )
{
    int depth = 0;

    for (;;)
    {
        if (*p == '"') { if (!(p = json_skip_string( p ))) return NULL; continue; }
        if (!*p) return NULL;
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') { if (!depth) return p; depth--; }
        else if (*p == ',' && !depth) return p;
        p++;
    }
}

static WCHAR *json_decode_string( const WCHAR *p )
{
    const WCHAR *end = json_skip_string( p );
    WCHAR *ret, *out;

    if (!end || !(ret = out = malloc( (end - p) * sizeof(WCHAR) ))) return NULL;
    for (p++; p < end - 1; p++)
    {
        if (*p != '\\') { *out++ = *p; continue; }
        switch (*++p)
        {
        case 'b': *out++ = '\b'; break;
        case 'f': *out++ = '\f'; break;
        case 'n': *out++ = '\n'; break;
        case 'r': *out++ = '\r'; break;
        case 't': *out++ = '\t'; break;
        case 'u':
            if (end - 1 - p <= 4 || (hex_value( p[1] ) | hex_value( p[2] ) | hex_value( p[3] ) | hex_value( p[4] )) < 0)
            {
                free( ret );
                return NULL;
            }
            *out++ = hex_value( p[1] ) << 12 | hex_value( p[2] ) << 8 | hex_value( p[3] ) << 4 | hex_value( p[4] );
            p += 4;
            break;
        default: *out++ = *p; break;
        }
    }
    *out = 0;
    return ret;
}

static WCHAR *json_get( const WCHAR *json, const WCHAR *key )
{
    const WCHAR *p = json_skip_space( json ), *name, *end;
    size_t key_len = wcslen( key );
    WCHAR *ret;

    if (*p++ != '{') return NULL;
    for (;;)
    {
        p = json_skip_space( p );
        if (*p != '"' || !(end = json_skip_string( name = p ))) return NULL;
        p = json_skip_space( end );
        if (*p++ != ':') return NULL;
        p = json_skip_space( p );
        if (end - name - 2 == key_len && !wcsncmp( name + 1, key, key_len ))
        {
            if (*p == '[') p = json_skip_space( p + 1 );
            if (*p == '"') return json_decode_string( p );
            if (*p == '{' || *p == '[') return NULL;
            for (end = p; *end && !wcschr( L",}] \t\r\n", *end ); end++);
            if (end == p || !(ret = malloc( (end - p + 1) * sizeof(WCHAR) ))) return NULL;
            memcpy( ret, p, (end - p) * sizeof(WCHAR) );
            ret[end - p] = 0;
            return ret;
        }
        if (!(p = json_skip_value( p )) || *p++ != ',') return NULL;
    }
}

/* Only letters, digits, '-', '.' and '_': safe in URL paths and registry key names. */
static BOOL is_safe_name( const WCHAR *str )
{
    if (!str || !*str || !str[wcsspn( str, L"." )]) return FALSE;
    for (; *str; str++)
        if (*str > 0x7f || (!iswalnum( *str ) && !wcschr( L"-._", *str ))) return FALSE;
    return TRUE;
}

/* An app's own redirect URI, in a form Entra accepts (https://learn.microsoft.com/en-us/entra/identity-platform/reply-url):
 * https://<host>/<path> or http://localhost or 127.0.0.1[:port]/<path>, without query, fragment, user info or special characters. */
static BOOL is_allowed_redirect_uri( const WCHAR *uri )
{
    BOOL loopback = !wcsnicmp( uri, L"http://localhost", 16 ) || !wcsnicmp( uri, L"http://127.0.0.1", 16 );
    const WCHAR *rest;

    if (!loopback && wcsnicmp( uri, L"https://", 8 )) return FALSE;
    rest = uri + (loopback ? 16 : 8);
    if (wcslen( uri ) > 256 || !wcschr( rest, '/' ) || (loopback ? *rest != ':' && *rest != '/' : !iswalnum( *rest )))
        return FALSE;
    for (; *rest; rest++)
        if (*rest > 0x7f || (!iswalnum( *rest ) && !wcschr( L"-._~/:%", *rest ))) return FALSE;
    return TRUE;
}

static const WCHAR *find_param( const struct aad_request *request, const WCHAR *name )
{
    UINT32 i;

    for (i = 0; i < request->param_count; i++)
        if (request->params[i].name && !wcsicmp( request->params[i].name, name )) return request->params[i].value;
    /* WebTokenRequest.Properties spells it LoginHint */
    if (!wcscmp( name, L"login_hint" )) return find_param( request, L"LoginHint" );
    return NULL;
}

/* Accepts "https://<sign-in host>/<tenant>[/...]" or a bare tenant name. */
static HRESULT parse_authority( const WCHAR *authority, struct context *ctx )
{
    static const WCHAR *hosts[] = { L"login.microsoftonline.com", L"login.microsoft.com",
                                    L"login.microsoftonline.us", L"login.partner.microsoftonline.cn" };
    const WCHAR *p = authority, *end;
    UINT i;

    ctx->host = hosts[0];
    if (!p || !*p) p = L"organizations";
    else if (!wcsnicmp( p, L"https://", 8 ))
    {
        p += 8;
        end = p + wcscspn( p, L"/?#" );
        for (i = 0, ctx->host = NULL; i < ARRAY_SIZE(hosts); i++)
            if (wcslen( hosts[i] ) == end - p && !wcsnicmp( p, hosts[i], end - p )) ctx->host = hosts[i];
        if (!ctx->host) return E_INVALIDARG;
        p = *end == '/' ? end + 1 : L"";
    }
    end = p + wcscspn( p, L"/?#" );
    if (end == p) p = L"organizations", end = p + wcslen( p );
    if (end - p >= ARRAY_SIZE(ctx->tenant)) return E_INVALIDARG;
    memcpy( ctx->tenant, p, (end - p) * sizeof(WCHAR) );
    ctx->tenant[end - p] = 0;
    return is_safe_name( ctx->tenant ) ? S_OK : E_INVALIDARG;
}

static BOOL is_common_tenant( const WCHAR *tenant )
{
    return !wcsicmp( tenant, L"organizations" ) || !wcsicmp( tenant, L"common" );
}

static void buffer_add_endpoint( struct buffer *buffer, const struct context *ctx, const WCHAR *tenant, const WCHAR *name )
{
    buffer_add( buffer, L"https://" );
    buffer_add( buffer, ctx->host );
    buffer_add( buffer, L"/" );
    buffer_add( buffer, tenant );
    buffer_add( buffer, ctx->resource ? L"/oauth2/" : L"/oauth2/v2.0/" );
    buffer_add( buffer, name );
}

/* Adds scope or resource, the parameter that names the token's target. */
static void buffer_add_target( struct buffer *buffer, const struct context *ctx )
{
    if (ctx->resource) buffer_add_param( buffer, L"resource", ctx->resource );
    else buffer_add_param( buffer, L"scope", ctx->scope );
}

static WCHAR *build_scope( const WCHAR *scope )
{
    static const WCHAR *oidc_scopes[] = { L"openid", L"profile", L"offline_access" };
    struct buffer buffer = {0};
    const WCHAR *p;
    size_t len;
    UINT i;

    if (scope) buffer_add( &buffer, scope );
    for (i = 0; i < ARRAY_SIZE(oidc_scopes); i++)
    {
        len = wcslen( oidc_scopes[i] );
        for (p = buffer.data; p && (p = wcsstr( p, oidc_scopes[i] )); p += len)
            if ((p == buffer.data || p[-1] == ' ') && (!p[len] || p[len] == ' ')) break;
        if (p) continue;
        if (buffer.len) buffer_add( &buffer, L" " );
        buffer_add( &buffer, oidc_scopes[i] );
    }
    return buffer_detach( &buffer );
}

/* Registry cache: HKCU\Software\Wine\WebAuth\Accounts\<account id> holds UserName, Authority,
 * TenantId and a RefreshTokens subkey with one CryptProtectData blob per client id. */
static WCHAR *reg_get_string( HKEY key, const WCHAR *name )
{
    DWORD size = 0;
    WCHAR *ret;

    if (RegGetValueW( key, NULL, name, RRF_RT_REG_SZ, NULL, NULL, &size ) || !(ret = malloc( size ))) return NULL;
    if (!RegGetValueW( key, NULL, name, RRF_RT_REG_SZ, NULL, ret, &size )) return ret;
    free( ret );
    return NULL;
}

static HKEY open_account_key( const WCHAR *account_id, BOOL create )
{
    WCHAR path[MAX_PATH];
    HKEY key;

    if (!is_safe_name( account_id ) || wcslen( account_id ) > 100) return NULL;
    swprintf( path, ARRAY_SIZE(path), ACCOUNTS_KEY L"\\%s", account_id );
    if (create ? RegCreateKeyExW( HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL )
               : RegOpenKeyExW( HKEY_CURRENT_USER, path, 0, KEY_READ, &key )) return NULL;
    return key;
}

static WCHAR *load_account_value( const WCHAR *account_id, const WCHAR *name )
{
    HKEY key = open_account_key( account_id, FALSE );
    WCHAR *ret;

    if (!key) return NULL;
    ret = reg_get_string( key, name );
    RegCloseKey( key );
    return ret;
}

/* serializes cache writes against sign-out */
static CRITICAL_SECTION cache_cs;
static CRITICAL_SECTION_DEBUG cache_cs_debug =
{
    0, 0, &cache_cs,
    { &cache_cs_debug.ProcessLocksList, &cache_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": cache_cs") }
};
static CRITICAL_SECTION cache_cs = { &cache_cs_debug, -1, 0, 0, 0, 0 };

/* Wine's DPAPI derives its key from the user name and public values (see store_refresh_token), so the
 * entropy adds a random key kept outside the prefix: a copied prefix then holds no usable refresh token.
 * https://learn.microsoft.com/en-us/entra/identity-platform/refresh-tokens asks to store them safely. */
static BOOL get_entropy( const WCHAR *client_id, BYTE buffer[64 * sizeof(WCHAR) + WEBAUTH_KEY_SIZE], DATA_BLOB *entropy )
{
    struct get_key_params params;
    DWORD len = wcslen( client_id ) * sizeof(WCHAR);
    NTSTATUS status;

    if (len > 64 * sizeof(WCHAR)) return FALSE;
    if ((status = BCryptGenRandom( NULL, params.key, sizeof(params.key), BCRYPT_USE_SYSTEM_PREFERRED_RNG ))
        || (!__wine_unixlib_handle && (status = __wine_init_unix_call()))
        || (status = WINE_UNIX_CALL( unix_get_key, &params )))
    {
        WARN( "no webauth.key in $XDG_DATA_HOME/wine-ai or ~/.local/share/wine-ai (status %#lx), so refresh tokens"
              " are not stored\n", status );
        return FALSE;
    }
    memcpy( buffer, client_id, len );
    memcpy( buffer + len, params.key, sizeof(params.key) );
    SecureZeroMemory( &params, sizeof(params) );
    entropy->pbData = buffer;
    entropy->cbData = len + sizeof(params.key);
    return TRUE;
}

/* call with cache_cs held */
static void store_refresh_token( HKEY tokens, const WCHAR *client_id, const WCHAR *refresh_token )
{
    DATA_BLOB in = { wcslen( refresh_token ) * sizeof(WCHAR), (BYTE *)refresh_token }, out, entropy;
    BYTE buffer[64 * sizeof(WCHAR) + WEBAUTH_KEY_SIZE];

    /* Wine's DPAPI has no per-user secret, so without the key file the token would be readable
     * by anyone with the prefix: drop it instead, and the user signs in again. */
    if (!get_entropy( client_id, buffer, &entropy )) RegDeleteValueW( tokens, client_id );
    else if (CryptProtectData( &in, NULL, &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out ))
    {
        RegSetValueExW( tokens, client_id, 0, REG_BINARY, out.pbData, out.cbData );
        LocalFree( out.pbData );
    }
    SecureZeroMemory( buffer, sizeof(buffer) );
}

static WCHAR *load_refresh_token( const WCHAR *account_id, const WCHAR *client_id )
{
    HKEY key = open_account_key( account_id, FALSE ), tokens;
    DATA_BLOB in = {0}, out = {0}, entropy, old_entropy = { wcslen( client_id ) * sizeof(WCHAR), (BYTE *)client_id };
    BYTE buffer[64 * sizeof(WCHAR) + WEBAUTH_KEY_SIZE];
    BOOL migrate = FALSE;
    WCHAR *ret = NULL;

    if (!key) return NULL;
    /* tokens stored before the key file existed use only the client id as entropy */
    if (!RegGetValueW( key, L"RefreshTokens", client_id, RRF_RT_REG_BINARY, NULL, NULL, &in.cbData )
        && (in.pbData = malloc( in.cbData ))
        && !RegGetValueW( key, L"RefreshTokens", client_id, RRF_RT_REG_BINARY, NULL, in.pbData, &in.cbData )
        && ((get_entropy( client_id, buffer, &entropy )
             && CryptUnprotectData( &in, NULL, &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out ))
            || (migrate = CryptUnprotectData( &in, NULL, &old_entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out ))))
    {
        if ((ret = malloc( out.cbData + sizeof(WCHAR) )))
        {
            memcpy( ret, out.pbData, out.cbData );
            ret[out.cbData / sizeof(WCHAR)] = 0;
        }
        SecureZeroMemory( out.pbData, out.cbData );
        LocalFree( out.pbData );
    }
    SecureZeroMemory( buffer, sizeof(buffer) );
    free( in.pbData );
    if (ret && migrate)
    {
        /* open, not create, so a sign-out in between is not undone */
        EnterCriticalSection( &cache_cs );
        if (!RegOpenKeyExW( key, L"RefreshTokens", 0, KEY_SET_VALUE, &tokens ))
        {
            store_refresh_token( tokens, client_id, ret );
            RegCloseKey( tokens );
        }
        LeaveCriticalSection( &cache_cs );
    }
    RegCloseKey( key );
    TRACE( "account %s client %s: refresh token length %Iu%s\n", debugstr_w(account_id), debugstr_w(client_id),
           ret ? wcslen( ret ) : 0, migrate ? ", migrated" : "" );
    return ret;
}

static void reg_set_string( HKEY key, const WCHAR *name, const WCHAR *value )
{
    if (value) RegSetValueExW( key, name, 0, REG_SZ, (const BYTE *)value, (wcslen( value ) + 1) * sizeof(WCHAR) );
}

static void save_account( const WCHAR *account_id, const WCHAR *user_name, const WCHAR *authority,
                          const WCHAR *tenant_id, const WCHAR *client_id, const WCHAR *refresh_token )
{
    HKEY key, tokens;

    EnterCriticalSection( &cache_cs );
    if (!(key = open_account_key( account_id, TRUE ))) { LeaveCriticalSection( &cache_cs ); return; }
    reg_set_string( key, L"UserName", user_name );
    reg_set_string( key, L"Authority", authority );
    reg_set_string( key, L"TenantId", tenant_id );
    if (refresh_token && !RegCreateKeyExW( key, L"RefreshTokens", 0, NULL, 0, KEY_SET_VALUE, NULL, &tokens, NULL ))
    {
        store_refresh_token( tokens, client_id, refresh_token );
        RegCloseKey( tokens );
    }
    RegCloseKey( key );
    LeaveCriticalSection( &cache_cs );
}

/* Silent requests use the requested account, else the account named by login_hint, else the only one. */
static WCHAR *choose_account( const struct aad_request *request )
{
    const WCHAR *hint = find_param( request, L"login_hint" );
    struct aad_account *accounts;
    WCHAR *ret = NULL;
    UINT32 i, count;

    if (request->account_id) return wcsdup( request->account_id );
    if (FAILED(aad_enum_accounts( &accounts, &count ))) return NULL;
    for (i = 0; i < count && !ret; i++)
        if ((hint && accounts[i].user_name && !wcsicmp( hint, accounts[i].user_name )) || (!hint && count == 1))
            ret = wcsdup( accounts[i].account_id );
    aad_free_accounts( accounts, count );
    return ret;
}

/* POSTs a form to the token endpoint and returns the JSON response body, whatever the HTTP status. */
static WCHAR *http_post( const WCHAR *url, const WCHAR *form )
{
    WCHAR host[256], path[1024];
    URL_COMPONENTSW components = { sizeof(components) };
    HINTERNET session, connection = NULL, request = NULL;
    char *body = utf8_from_wide( form ), *response = NULL, *data;
    DWORD size = 0, read;
    WCHAR *ret = NULL;

    components.lpszHostName = host;
    components.dwHostNameLength = ARRAY_SIZE(host);
    components.lpszUrlPath = path;
    components.dwUrlPathLength = ARRAY_SIZE(path);
    if (!body || !WinHttpCrackUrl( url, 0, 0, &components )) { free_secret_utf8( body ); return NULL; }

    if ((session = WinHttpOpen( L"Wine WebAuth", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0 ))
        && (connection = WinHttpConnect( session, host, components.nPort, 0 ))
        && (request = WinHttpOpenRequest( connection, L"POST", path, NULL, NULL, NULL, WINHTTP_FLAG_SECURE ))
        /* never resend codes or tokens to another location */
        && WinHttpSetOption( request, WINHTTP_OPTION_DISABLE_FEATURE, &(DWORD){WINHTTP_DISABLE_REDIRECTS}, sizeof(DWORD) )
        && WinHttpSendRequest( request, L"Content-Type: application/x-www-form-urlencoded\r\n", -1,
                               body, strlen( body ), strlen( body ), 0 )
        && WinHttpReceiveResponse( request, NULL ))
    {
        for (;;)
        {
            if (size > 1024 * 1024 || !(data = malloc( size + 4096 + 1 ))) break; /* token responses are small */
            if (response) memcpy( data, response, size );
            free_secret_utf8( response );
            response = data;
            response[size] = 0;
            if (!WinHttpReadData( request, response + size, 4096, &read ) || !read) break;
            size += read;
            response[size] = 0;
        }
        if (response) ret = wide_from_utf8( response, size );
    }
    else WARN( "request to %s failed, error %lu\n", debugstr_w(url), GetLastError() );
    TRACE( "%s: response length %lu\n", debugstr_w(url), size );

    free_secret_utf8( response );
    free_secret_utf8( body );
    WinHttpCloseHandle( request );
    WinHttpCloseHandle( connection );
    WinHttpCloseHandle( session );
    return ret;
}

/* Sign-in window: an out-of-process Internet Explorer, as Gecko serves one thread per process and
 * the calling application may already use it; a DWebBrowserEvents2 sink catches the redirect. */
struct sign_in
{
    IDispatch IDispatch_iface;
    const WCHAR *redirect_uri;
    WCHAR *response;             /* the redirect URL, NULL until the browser reaches it */
};

static struct sign_in *impl_from_IDispatch( IDispatch *iface )
{
    return CONTAINING_RECORD( iface, struct sign_in, IDispatch_iface );
}

static HRESULT WINAPI events_QueryInterface( IDispatch *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IDispatch ) || IsEqualGUID( iid, &DIID_DWebBrowserEvents2 ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

/* The sink lives on the stack of run_sign_in_window, which outlives the connection. */
static ULONG WINAPI events_AddRef( IDispatch *iface ) { return 2; }
static ULONG WINAPI events_Release( IDispatch *iface ) { return 1; }

static HRESULT WINAPI events_GetTypeInfoCount( IDispatch *iface, UINT *count )
{
    *count = 0;
    return S_OK;
}

static HRESULT WINAPI events_GetTypeInfo( IDispatch *iface, UINT index, LCID lcid, ITypeInfo **info )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI events_GetIDsOfNames( IDispatch *iface, REFIID iid, LPOLESTR *names, UINT count, LCID lcid, DISPID *ids )
{
    return E_NOTIMPL;
}

/* BeforeNavigate2 (also fired for HTTP redirects) and NavigateError both take the URL as second
 * argument and Cancel as last one; rgvarg holds the arguments in reverse order. */
static HRESULT WINAPI events_Invoke( IDispatch *iface, DISPID id, REFIID iid, LCID lcid, WORD flags,
                                     DISPPARAMS *params, VARIANT *result, EXCEPINFO *excep, UINT *arg_err )
{
    struct sign_in *sign_in = impl_from_IDispatch( iface );
    size_t len = wcslen( sign_in->redirect_uri );
    VARIANT *url, *cancel;

    TRACE( "event %ld, %u args\n", id, params->cArgs );
    if ((id != DISPID_BEFORENAVIGATE2 && id != DISPID_NAVIGATEERROR) || params->cArgs < 3) return S_OK;
    url = &params->rgvarg[params->cArgs - 2];
    if (V_VT(url) == (VT_BYREF | VT_VARIANT)) url = V_VARIANTREF(url);
    if (V_VT(url) != VT_BSTR || !V_BSTR(url) || wcsnicmp( V_BSTR(url), sign_in->redirect_uri, len )
        || !wcschr( L"?#", V_BSTR(url)[len] ))
        return S_OK;

    TRACE( "redirect reached by event %ld, length %Iu\n", id, wcslen( V_BSTR(url) ) );
    cancel = &params->rgvarg[0];
    if (V_VT(cancel) == (VT_BYREF | VT_BOOL)) *V_BOOLREF(cancel) = VARIANT_TRUE;
    if (!sign_in->response) sign_in->response = wcsdup( V_BSTR(url) );
    return S_OK;
}

static const IDispatchVtbl events_vtbl =
{
    events_QueryInterface,
    events_AddRef,
    events_Release,
    events_GetTypeInfoCount,
    events_GetTypeInfo,
    events_GetIDsOfNames,
    events_Invoke,
};

static HRESULT run_sign_in_window( HWND parent, const WCHAR *url, const WCHAR *redirect_uri, WCHAR **response )
{
    struct sign_in sign_in = { {&events_vtbl}, redirect_uri };
    IWebBrowser2 *browser = NULL;
    SHANDLE_PTR handle = 0;
    DWORD cookie = 0;
    VARIANT target, empty = {{{ VT_EMPTY }}};
    HWND hwnd = NULL;
    RECT rect;
    MSG msg;
    HRESULT hr;

    *response = NULL;
    if (FAILED(hr = CoInitializeEx( NULL, COINIT_APARTMENTTHREADED )))
    {
        ERR( "sign-in needs a single-threaded apartment, hr %#lx\n", hr );
        return hr;
    }

    if (SUCCEEDED(hr = CoCreateInstance( &CLSID_InternetExplorer, NULL, CLSCTX_LOCAL_SERVER, &IID_IWebBrowser2, (void **)&browser ))
        && SUCCEEDED(hr = AtlAdvise( (IUnknown *)browser, (IUnknown *)&sign_in.IDispatch_iface, &DIID_DWebBrowserEvents2, &cookie ))
        && SUCCEEDED(hr = IWebBrowser2_get_HWND( browser, &handle )))
    {
        hwnd = (HWND)handle;
        /* not every browser version supports these; the redirect is caught either way */
        IWebBrowser2_put_AddressBar( browser, VARIANT_FALSE );
        IWebBrowser2_put_ToolBar( browser, FALSE );
        IWebBrowser2_put_MenuBar( browser, VARIANT_FALSE );
        IWebBrowser2_put_StatusBar( browser, VARIANT_FALSE );
        if (!parent || !GetWindowRect( parent, &rect )) SystemParametersInfoW( SPI_GETWORKAREA, 0, &rect, 0 );
        SetWindowPos( hwnd, HWND_TOP, (rect.left + rect.right - 500) / 2, (rect.top + rect.bottom - 650) / 2,
                      500, 650, SWP_NOACTIVATE );
        V_VT(&target) = VT_BSTR;
        if (!(V_BSTR(&target) = SysAllocString( url ))) hr = E_OUTOFMEMORY;
        /* the optional arguments are unique pointers in-process but cannot be NULL across processes */
        else hr = IWebBrowser2_Navigate2( browser, &target, &empty, &empty, &empty, &empty );
        SysFreeString( V_BSTR(&target) );
    }

    if (SUCCEEDED(hr) && SUCCEEDED(hr = IWebBrowser2_put_Visible( browser, VARIANT_TRUE )))
    {
        SetForegroundWindow( hwnd );
        /* the sink is called from this thread's message loop; closing hides the browser window
         * while we hold a reference, and a dead server takes the window away */
        while (!sign_in.response && IsWindowVisible( hwnd ))
        {
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 500, QS_ALLINPUT );
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
            {
                TranslateMessage( &msg );
                DispatchMessageW( &msg );
            }
        }
        if (!(*response = sign_in.response)) hr = AAD_E_USER_CANCEL;
    }
    else ERR( "cannot start the browser, hr %#lx\n", hr );

    if (cookie) AtlUnadvise( (IUnknown *)browser, &DIID_DWebBrowserEvents2, cookie );
    if (browser)
    {
        if (FAILED(IWebBrowser2_Quit( browser )) && IsWindow( hwnd )) PostMessageW( hwnd, WM_CLOSE, 0, 0 );
        IWebBrowser2_Release( browser );
    }
    CoUninitialize();
    TRACE( "returning %#lx\n", hr );
    return hr;
}

struct sign_in_thread_params
{
    HWND parent;
    const WCHAR *url;
    const WCHAR *redirect_uri;
    WCHAR *response;
    HRESULT hr;
};

static DWORD WINAPI sign_in_thread( void *arg )
{
    struct sign_in_thread_params *params = arg;
    params->hr = run_sign_in_window( params->parent, params->url, params->redirect_uri, &params->response );
    return 0;
}

/* The caller may be a thread pool thread in any apartment; the browser needs a fresh STA thread. */
static HRESULT sign_in_on_ui_thread( HWND parent, const WCHAR *url, const WCHAR *redirect_uri, WCHAR **response )
{
    struct sign_in_thread_params params = { parent, url, redirect_uri, NULL, E_FAIL };
    HANDLE thread;

    if (!(thread = CreateThread( NULL, 0, sign_in_thread, &params, 0, NULL ))) return HRESULT_FROM_WIN32( GetLastError() );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    *response = params.response;
    return params.hr;
}

/* Returns the URL-decoded value of a query or fragment parameter. */
static WCHAR *query_get( const WCHAR *url, const WCHAR *name )
{
    const WCHAR *p = url + wcscspn( url, L"?#" ), *end;
    size_t len = wcslen( name );
    char *utf8, *out;
    WCHAR *ret = NULL;

    while (*p)
    {
        p++;
        end = p + wcscspn( p, L"&#" );
        if (end - p > len && p[len] == '=' && !wcsncmp( p, name, len ) && (out = utf8 = malloc( end - p + 1 )))
        {
            for (p += len + 1; p < end; p++)
            {
                if (*p == '+') *out++ = ' ';
                else if (*p == '%' && end - p > 2 && (hex_value( p[1] ) | hex_value( p[2] )) >= 0)
                {
                    *out++ = hex_value( p[1] ) << 4 | hex_value( p[2] );
                    p += 2;
                }
                else *out++ = (char)*p;
            }
            ret = wide_from_utf8( utf8, out - utf8 );
            SecureZeroMemory( utf8, out - utf8 );
            free( utf8 );
            return ret;
        }
        p = end;
    }
    return NULL;
}

static UINT32 aadsts_code( const WCHAR *json, const WCHAR *description )
{
    WCHAR *code = json ? json_get( json, L"error_codes" ) : NULL;
    const WCHAR *p;
    UINT32 ret = 0;

    if (code) ret = wcstoul( code, NULL, 10 );
    else if (description && (p = wcsstr( description, L"AADSTS" ))) ret = wcstoul( p + 6, NULL, 10 );
    free( code );
    return ret;
}

static HRESULT set_error( struct aad_result *result, HRESULT hr, const WCHAR *error, const WCHAR *description, const WCHAR *json )
{
    WARN( "error %s, description length %Iu\n", debugstr_w(error), description ? wcslen( description ) : 0 );
    result->provider_error = aadsts_code( json, description );
    result->error_message = description ? wcsdup( description ) : NULL;
    return hr;
}

/* Interactive leg: authorization request in the sign-in window, then the code redemption form. */
static HRESULT sign_in_interactive( struct context *ctx, struct aad_result *result, struct buffer *form )
{
    static const WCHAR *forwarded[] = { L"login_hint", L"domain_hint", L"prompt", L"claims", L"mkt" };
    const struct aad_request *request = ctx->request;
    WCHAR *verifier = random_base64url( 32 ), *challenge = NULL, *state = random_base64url( 16 );
    WCHAR *url = NULL, *response = NULL, *value = NULL, *description = NULL, *code = NULL;
    struct buffer buffer = {0};
    const WCHAR *param;
    HRESULT hr = E_OUTOFMEMORY;
    UINT i;

    if (!verifier || !state || !(challenge = pkce_challenge( verifier ))) goto done;

    buffer_add_endpoint( &buffer, ctx, ctx->tenant, L"authorize?" );
    buffer_add_param( &buffer, L"client_id", request->client_id );
    buffer_add_param( &buffer, L"response_type", L"code" );
    buffer_add_param( &buffer, L"redirect_uri", ctx->redirect_uri );
    if (ctx->resource) buffer_add_param( &buffer, L"scope", L"openid" );
    buffer_add_target( &buffer, ctx );
    buffer_add_param( &buffer, L"response_mode", L"query" );
    buffer_add_param( &buffer, L"state", state );
    buffer_add_param( &buffer, L"code_challenge", challenge );
    buffer_add_param( &buffer, L"code_challenge_method", L"S256" );
    for (i = 0; i < ARRAY_SIZE(forwarded); i++)
    {
        if (request->force_prompt && !wcscmp( forwarded[i], L"prompt" )) param = L"login";
        else param = find_param( request, forwarded[i] );
        if (!param && !wcscmp( forwarded[i], L"login_hint" ) && request->account_id)
            param = value = load_account_value( request->account_id, L"UserName" );
        if (param) buffer_add_param( &buffer, forwarded[i], param );
    }
    if (!(url = buffer_detach( &buffer ))) goto done;

    if (FAILED(hr = sign_in_on_ui_thread( request->parent, url, ctx->redirect_uri, &response ))) goto done;

    free( value );
    value = query_get( response, L"state" );
    if (!value || wcscmp( value, state ))
    {
        ERR( "state mismatch in the sign-in response\n" );
        hr = E_ACCESSDENIED;
        goto done;
    }
    free( value );
    if ((value = query_get( response, L"error" )))
    {
        description = query_get( response, L"error_description" );
        hr = set_error( result, E_FAIL, value, description, NULL );
        goto done;
    }
    if (!(code = query_get( response, L"code" )))
    {
        hr = E_FAIL;
        goto done;
    }
    TRACE( "authorization code length %Iu\n", wcslen( code ) );

    buffer_add_param( form, L"grant_type", L"authorization_code" );
    buffer_add_param( form, L"client_id", request->client_id );
    buffer_add_param( form, L"code", code );
    buffer_add_param( form, L"redirect_uri", ctx->redirect_uri );
    buffer_add_param( form, L"code_verifier", verifier );
    buffer_add_target( form, ctx );
    hr = form->failed ? E_OUTOFMEMORY : S_OK;

done:
    free_secret( verifier );
    free( challenge );
    free_secret( state );
    free( url );
    free_secret( response );
    free( value );
    free( description );
    free_secret( code );
    return hr;
}

/* Silent leg: refresh token grant with the cached refresh token of the account. */
static HRESULT sign_in_silent( struct context *ctx, struct buffer *form )
{
    WCHAR *refresh_token;

    if (!(ctx->account_id = choose_account( ctx->request ))
        || !(refresh_token = load_refresh_token( ctx->account_id, ctx->request->client_id )))
    {
        TRACE( "no cached sign-in for client %s\n", debugstr_w(ctx->request->client_id) );
        return AAD_E_INTERACTION_REQUIRED;
    }
    buffer_add_param( form, L"grant_type", L"refresh_token" );
    buffer_add_param( form, L"client_id", ctx->request->client_id );
    buffer_add_param( form, L"refresh_token", refresh_token );
    buffer_add_target( form, ctx );
    free_secret( refresh_token );
    return form->failed ? E_OUTOFMEMORY : S_OK;
}

static void add_prop( struct aad_result *result, const WCHAR *name, const WCHAR *value )
{
    struct aad_param *prop = &result->props[result->prop_count];

    if (!value || !(prop->name = wcsdup( name ))) return;
    if ((prop->value = wcsdup( value ))) result->prop_count++;
    else free( prop->name );
}

struct claims
{
    WCHAR *oid, *tid, *upn, *name;
};

static void decode_id_token( const WCHAR *id_token, struct claims *claims )
{
    const WCHAR *payload = id_token ? wcschr( id_token, '.' ) : NULL;
    WCHAR *json;
    char *utf8;

    if (!payload || !(utf8 = base64url_decode( payload + 1, wcscspn( payload + 1, L"." ) ))) return;
    if ((json = wide_from_utf8( utf8, -1 )))
    {
        claims->oid = json_get( json, L"oid" );
        claims->tid = json_get( json, L"tid" );
        if (!(claims->upn = json_get( json, L"preferred_username" )) && !(claims->upn = json_get( json, L"upn" )))
            claims->upn = json_get( json, L"unique_name" );
        claims->name = json_get( json, L"name" );
        free_secret( json );
    }
    free_secret_utf8( utf8 );
}

/* Turns a token endpoint response into the result and updates the cache. */
static HRESULT process_token_response( struct context *ctx, const WCHAR *json, struct aad_result *result )
{
    WCHAR *access_token = json_get( json, L"access_token" ), *error = json_get( json, L"error" );
    WCHAR *refresh_token = NULL, *id_token = NULL, *expires_in = NULL, *scope = NULL, *description = NULL;
    WCHAR *account_id = NULL, *client_info = NULL, authority[256], expires_on[32];
    struct claims claims = {0};
    char info[256];
    HRESULT hr = E_FAIL;

    if (error || !access_token)
    {
        description = json_get( json, L"error_description" );
        if (!ctx->request->interactive && error && (!wcscmp( error, L"interaction_required" ) || !wcscmp( error, L"invalid_grant" )
            || !wcscmp( error, L"login_required" ) || !wcscmp( error, L"consent_required" )))
            hr = AAD_E_INTERACTION_REQUIRED;
        hr = set_error( result, hr, error, description, json );
        goto done;
    }

    refresh_token = json_get( json, L"refresh_token" );
    id_token = json_get( json, L"id_token" );
    expires_in = json_get( json, L"expires_in" );
    scope = json_get( json, L"scope" );
    TRACE( "access token length %Iu, refresh token length %Iu, id token length %Iu\n", wcslen( access_token ),
           refresh_token ? wcslen( refresh_token ) : 0, id_token ? wcslen( id_token ) : 0 );

    decode_id_token( id_token, &claims );
    if (ctx->account_id && (!claims.oid || !claims.tid))
    {
        /* a refresh may return no id_token: fall back to the cached account */
        free( claims.oid );
        free( claims.tid );
        if ((claims.oid = wcsdup( ctx->account_id ))) claims.oid[wcscspn( claims.oid, L"." )] = 0;
        claims.tid = load_account_value( ctx->account_id, L"TenantId" );
    }
    if (!claims.upn && ctx->account_id) claims.upn = load_account_value( ctx->account_id, L"UserName" );
    if (!claims.oid || !claims.tid || !is_safe_name( claims.oid ) || !is_safe_name( claims.tid )
        || !(account_id = malloc( (wcslen( claims.oid ) + wcslen( claims.tid ) + 2) * sizeof(WCHAR) )))
    {
        ERR( "no usable oid and tid claims in the response\n" );
        goto done;
    }
    swprintf( account_id, wcslen( claims.oid ) + wcslen( claims.tid ) + 2, L"%s.%s", claims.oid, claims.tid );
    if (ctx->account_id && wcsicmp( account_id, ctx->account_id ))
    {
        ERR( "the response is for a different account\n" );
        goto done;
    }
    swprintf( authority, ARRAY_SIZE(authority), L"https://%s/%s", ctx->host, claims.tid );
    snprintf( info, sizeof(info), "{\"uid\":\"%ls\",\"utid\":\"%ls\"}", claims.oid, claims.tid );
    client_info = base64url_encode( (BYTE *)info, strlen( info ) );
    swprintf( expires_on, ARRAY_SIZE(expires_on), L"%I64u", (UINT64)time( NULL ) + (expires_in ? wcstoul( expires_in, NULL, 10 ) : 3600) );

    save_account( account_id, claims.upn, authority, claims.tid, ctx->request->client_id, refresh_token );

    if (!(result->props = calloc( 9, sizeof(*result->props) ))) { hr = E_OUTOFMEMORY; goto done; }
    add_prop( result, L"Authority", authority );
    add_prop( result, L"TenantId", claims.tid );
    add_prop( result, L"UPN", claims.upn );
    add_prop( result, L"OID", claims.oid );
    add_prop( result, L"DisplayName", claims.name );
    /* MSAL.NET (MIT) reads wamcompat_id_token, wamcompat_client_info and wamcompat_scopes from WAM responses:
     * https://github.com/AzureAD/microsoft-authentication-library-for-dotnet/blob/4.50.0/src/client/Microsoft.Identity.Client/Platforms/Features/WamBroker/AadPlugin.cs
     * No public source names wamcompat_expires_on; it only follows the same naming. */
    add_prop( result, L"wamcompat_id_token", id_token );
    add_prop( result, L"wamcompat_client_info", client_info );
    add_prop( result, L"wamcompat_scopes", scope ? scope : ctx->resource ? ctx->resource : ctx->scope );
    add_prop( result, L"wamcompat_expires_on", expires_on );
    result->access_token = access_token;
    result->account_id = account_id;
    result->user_name = claims.upn ? wcsdup( claims.upn ) : NULL;
    access_token = account_id = NULL;
    hr = S_OK;

done:
    free_secret( access_token );
    free( error );
    free_secret( refresh_token );
    free_secret( id_token );
    free( expires_in );
    free( scope );
    free( description );
    free( account_id );
    free( client_info );
    free( claims.oid );
    free( claims.tid );
    free( claims.upn );
    free( claims.name );
    return hr;
}

HRESULT aad_acquire_token( const struct aad_request *request, struct aad_result *result )
{
    struct context ctx = { request };
    struct buffer form = {0}, url = {0};
    WCHAR *body = NULL, *endpoint = NULL, *json = NULL;
    const WCHAR *redirect_uri;
    HRESULT hr;

    TRACE( "authority %s, client %s, scope %s, account %s, %u params, parent %p, interactive %d, force_prompt %d\n",
           debugstr_w(request->authority), debugstr_w(request->client_id), debugstr_w(request->scope),
           debugstr_w(request->account_id), request->param_count, request->parent, request->interactive,
           request->force_prompt );

    memset( result, 0, sizeof(*result) );
    /* an interactive request for a known account only shows UI when the cache can't serve it; RequestTokenAsync
     * prompts "if necessary" and only ForceAuthentication always does:
     * https://learn.microsoft.com/en-us/uwp/api/windows.security.authentication.web.core.webauthenticationcoremanager.requesttokenasync
     * https://learn.microsoft.com/en-us/uwp/api/windows.security.authentication.web.core.webtokenrequestprompttype */
    if (request->interactive && !request->force_prompt && request->account_id)
    {
        struct aad_request silent = *request;

        silent.interactive = FALSE;
        if (SUCCEEDED(aad_acquire_token( &silent, result )) && result->error == S_OK) return S_OK;
        aad_free_result( result );
    }
    if (!request->client_id || !is_safe_name( request->client_id ) || wcslen( request->client_id ) > 64
        || FAILED(parse_authority( request->authority, &ctx )))
    {
        WARN( "invalid client id or authority\n" );
        return result->error = E_INVALIDARG;
    }
    /* without a redirect_uri of its own, the app is a WAM-enabled one, which registers the broker redirect URI:
     * https://learn.microsoft.com/en-us/entra/msal/dotnet/acquiring-tokens/desktop-mobile/wam#redirect-uri */
    swprintf( ctx.redirect_uri, ARRAY_SIZE(ctx.redirect_uri), L"ms-appx-web://Microsoft.AAD.BrokerPlugin/%s", request->client_id );
    if ((redirect_uri = find_param( request, L"redirect_uri" )))
    {
        if (wcsicmp( redirect_uri, ctx.redirect_uri ) && !is_allowed_redirect_uri( redirect_uri ))
        {
            WARN( "redirect uri %s not allowed\n", debugstr_w(redirect_uri) );
            return result->error = E_INVALIDARG;
        }
        wcscpy( ctx.redirect_uri, redirect_uri );
    }
    if (!(ctx.resource = find_param( request, L"resource" )) && !(ctx.scope = build_scope( request->scope )))
        return result->error = E_OUTOFMEMORY;

    if (request->interactive) hr = sign_in_interactive( &ctx, result, &form );
    else hr = sign_in_silent( &ctx, &form );

    if (SUCCEEDED(hr))
    {
        /* a silent request for a common authority goes to the account's home tenant */
        WCHAR *tenant = ctx.account_id && is_common_tenant( ctx.tenant ) ? load_account_value( ctx.account_id, L"TenantId" ) : NULL;
        buffer_add_endpoint( &url, &ctx, tenant && is_safe_name( tenant ) ? tenant : ctx.tenant, L"token" );
        free( tenant );
        if (!(body = buffer_detach( &form )) || !(endpoint = buffer_detach( &url ))) hr = E_OUTOFMEMORY;
        else if (!(json = http_post( endpoint, body ))) hr = HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CONNECT );
        else hr = process_token_response( &ctx, json, result );
    }
    else free_secret( buffer_detach( &form ) );

    free_secret( body );
    free_secret( json );
    free( endpoint );
    free( ctx.scope );
    free( ctx.account_id );
    TRACE( "returning %#lx, provider error %u\n", hr, result->provider_error );
    result->error = hr;
    return S_OK;
}

void aad_free_result( struct aad_result *result )
{
    UINT32 i;

    for (i = 0; i < result->prop_count; i++)
    {
        free( result->props[i].name );
        free_secret( result->props[i].value );
    }
    free( result->props );
    free( result->error_message );
    free_secret( result->access_token );
    free( result->account_id );
    free( result->user_name );
    memset( result, 0, sizeof(*result) );
}

HRESULT aad_enum_accounts( struct aad_account **accounts, UINT32 *count )
{
    DWORD i, keys = 0, len;
    WCHAR name[128];
    HKEY root, key;

    *accounts = NULL;
    *count = 0;
    if (RegOpenKeyExW( HKEY_CURRENT_USER, ACCOUNTS_KEY, 0, KEY_READ, &root )) return S_OK;
    if (!RegQueryInfoKeyW( root, NULL, NULL, NULL, &keys, NULL, NULL, NULL, NULL, NULL, NULL, NULL ) && keys
        && !(*accounts = calloc( keys, sizeof(**accounts) )))
    {
        RegCloseKey( root );
        return E_OUTOFMEMORY;
    }
    for (i = 0; i < keys; i++)
    {
        len = ARRAY_SIZE(name);
        if (RegEnumKeyExW( root, i, name, &len, NULL, NULL, NULL, NULL )) break;
        if (!(key = open_account_key( name, FALSE ))) continue;
        (*accounts)[*count].account_id = wcsdup( name );
        (*accounts)[*count].user_name = reg_get_string( key, L"UserName" );
        (*accounts)[*count].authority = reg_get_string( key, L"Authority" );
        (*count)++;
        RegCloseKey( key );
    }
    RegCloseKey( root );
    TRACE( "%u accounts\n", *count );
    return S_OK;
}

void aad_free_accounts( struct aad_account *accounts, UINT32 count )
{
    UINT32 i;

    for (i = 0; i < count; i++)
    {
        free( accounts[i].account_id );
        free( accounts[i].user_name );
        free( accounts[i].authority );
    }
    free( accounts );
}

HRESULT aad_sign_out( const WCHAR *account_id )
{
    HKEY root;
    LSTATUS status;

    TRACE( "account %s\n", debugstr_w(account_id) );
    if (!is_safe_name( account_id )) return E_INVALIDARG;
    if ((status = RegOpenKeyExW( HKEY_CURRENT_USER, ACCOUNTS_KEY, 0, KEY_ALL_ACCESS, &root ))) return HRESULT_FROM_WIN32( status );
    EnterCriticalSection( &cache_cs );
    status = RegDeleteTreeW( root, account_id );
    LeaveCriticalSection( &cache_cs );
    RegCloseKey( root );
    return HRESULT_FROM_WIN32( status );
}
