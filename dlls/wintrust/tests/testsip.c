/*
 * Subject interface package for the WTD_CHOICE_BLOB tests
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

#if 0
#pragma makedep testdll
#endif

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <mssip.h>

/* The subject is the blob content, the signed digest is its SHA-1. */

BOOL WINAPI TestSIPGet(SIP_SUBJECTINFO *subject, DWORD *encoding, DWORD index, DWORD *size,
 BYTE *signed_message)
{
    *encoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
    *size = subject->psBlob->cbMemSignedMsg;
    if (signed_message) memcpy(signed_message, subject->psBlob->pbMemSignedMsg, *size);
    return TRUE;
}

BOOL WINAPI TestSIPVerify(SIP_SUBJECTINFO *subject, SIP_INDIRECT_DATA *indirect)
{
    BYTE hash[20];
    DWORD hash_size = sizeof(hash);

    if (CryptHashCertificate(0, CALG_SHA1, 0, subject->psBlob->pbMemObject, subject->psBlob->cbMemObject,
         hash, &hash_size) && hash_size == indirect->Digest.cbData && !memcmp(hash, indirect->Digest.pbData, hash_size))
        return TRUE;
    SetLastError(TRUST_E_BAD_DIGEST);
    return FALSE;
}

BOOL WINAPI TestSIPUnused(void)
{
    return FALSE;
}
