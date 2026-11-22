/*
 * WINUDF - 8.3 (short) names
 *
 * UDF records long names only. Programs that ask for short names (FindFirst-
 * File, GetShortPathName, DOS programs, "dir /x") get Windows-style ones made
 * up here: the first six usable characters, "~" and a number, and the first
 * three of the extension (DOCUME~1, WINDOW~1.LOG); from the fifth name of a
 * kind on, two characters and four hex digits of a checksum of the long name
 * (DO3F2A~1), as Windows does. A name that is itself a valid 8.3 name has no
 * other, and no generated name ever equals one.
 *
 * Each directory gets its map of long to short names when one is first
 * needed: its names are taken in the order they are recorded, so the same
 * directory gets the same short names again. Names added afterwards take the
 * first free one, names removed give theirs back; the map lives as long as
 * the directory's FCB. A short name opens its file like the long one.
 */

#include "udn.h"

typedef struct _UDN_SHORT {
    struct _UDN_SHORT *NextLong;
    struct _UDN_SHORT *NextShort;
    ULONG       LongHash;
    ULONG       ShortHash;
    BOOLEAN     Generated;              /* FALSE: the long name is itself 8.3 */
    UCHAR       ShortLength;
    CHAR        Short[13];              /* upper case, as DOS shows it */
    USHORT      Length;
    UCHAR       Name[1];                /* the long name as recorded */
} UDN_SHORT, *PUDN_SHORT;

typedef struct _UDN_SHORT_MAP {
    ULONG       Buckets;                /* a power of two */
    ULONG       Count;
    PUDN_SHORT *ByLong;
    PUDN_SHORT *ByShort;
} UDN_SHORT_MAP, *PUDN_SHORT_MAP;

static ULONG
UdnBytesHash (
    const UCHAR *P,
    ULONG Length
    )
{
    ULONG H = 2166136261u, i;
    for (i = 0; i < Length; i++) {
        H = (H ^ P[i]) * 16777619u;
    }
    return H;
}

static ULONG
UdnLength (
    const CHAR *P
    )
{
    ULONG n = 0;
    while (P[n]) n++;
    return n;
}

/* characters DOS takes in a name as they are (after upcasing) */
static BOOLEAN
UdnShortChar (
    WCHAR C
    )
{
    if (C >= 'A' && C <= 'Z') return TRUE;
    if (C >= '0' && C <= '9') return TRUE;
    switch (C) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '(': case ')':
    case '-': case '@': case '^': case '_': case '`': case '{': case '}': case '~':
        return TRUE;
    }
    return FALSE;
}

/* Is the name a valid 8.3 name? Out gets it in upper case */
static BOOLEAN
UdnIs83 (
    PCUNICODE_STRING U,
    CHAR Out[13]
    )
{
    ULONG n = U->Length / sizeof(WCHAR), i, Base = 0, Ext = 0, o = 0;
    BOOLEAN Dot = FALSE;
    if (n == 0 || n > 12 || U->Buffer[0] == '.') {
        return FALSE;
    }
    for (i = 0; i < n; i++) {
        WCHAR C = RtlUpcaseUnicodeChar(U->Buffer[i]);
        if (C == '.') {
            if (Dot || i == n - 1) return FALSE;
            Dot = TRUE;
        } else if (!UdnShortChar(C)) {
            return FALSE;
        } else if (Dot) {
            if (++Ext > 3) return FALSE;
        } else {
            if (++Base > 8) return FALSE;
        }
        Out[o++] = (CHAR)C;
    }
    Out[o] = 0;
    return (BOOLEAN)(Base != 0);
}

/* The parts a generated name is made of: base (up to 6), extension (up to 3) */
static VOID
UdnShortParts (
    PCUNICODE_STRING U,
    CHAR Base[9],
    PULONG BaseLength,
    CHAR Ext[4],
    PULONG ExtLength,
    PUSHORT Check
    )
{
    ULONG n = U->Length / sizeof(WCHAR), i, LastDot = n, b = 0, e = 0;
    USHORT Sum = 0;
    for (i = 0; i < n; i++) {
        WCHAR C = RtlUpcaseUnicodeChar(U->Buffer[i]);
        Sum = (USHORT)(((Sum & 1) ? 0x8000 : 0) + (Sum >> 1) + C);
        if (U->Buffer[i] == '.' && i != 0) LastDot = i;
    }
    for (i = 0; i < n && b < 8; i++) {
        WCHAR C;
        if (i == LastDot) break;
        C = RtlUpcaseUnicodeChar(U->Buffer[i]);
        if (C == ' ' || C == '.') continue;     /* spaces and dots are dropped */
        Base[b++] = UdnShortChar(C) ? (CHAR)C : '_';
    }
    for (i = LastDot + 1; i < n && e < 3; i++) {
        WCHAR C = RtlUpcaseUnicodeChar(U->Buffer[i]);
        if (C == ' ' || C == '.') continue;
        Ext[e++] = UdnShortChar(C) ? (CHAR)C : '_';
    }
    *BaseLength = b;
    *ExtLength = e;
    *Check = Sum;
}

static PUDN_SHORT
UdnFindShort (
    PUDN_SHORT_MAP M,
    const CHAR *Short,
    ULONG Length
    )
{
    ULONG H = UdnBytesHash((const UCHAR *)Short, Length);
    PUDN_SHORT S;
    for (S = M->ByShort[H & (M->Buckets - 1)]; S != NULL; S = S->NextShort) {
        if (S->ShortHash == H && S->ShortLength == Length &&
            RtlCompareMemory(S->Short, Short, Length) == Length) {
            return S;
        }
    }
    return NULL;
}

static VOID
UdnLinkShort (
    PUDN_SHORT_MAP M,
    PUDN_SHORT S
    )
{
    S->ShortHash = UdnBytesHash((const UCHAR *)S->Short, S->ShortLength);
    S->NextShort = M->ByShort[S->ShortHash & (M->Buckets - 1)];
    M->ByShort[S->ShortHash & (M->Buckets - 1)] = S;
}

/* Gives S (whose long name is U) the first free generated name */
static VOID
UdnGenerate (
    PUDN_SHORT_MAP M,
    PUDN_SHORT S,
    PCUNICODE_STRING U
    )
{
    CHAR Base[9], Ext[4], Tail[12], Cand[13];
    ULONG BaseLength, ExtLength, Index, TailLength, Keep, i, o;
    USHORT Check;
    static const CHAR Hex[] = "0123456789ABCDEF";

    UdnShortParts(U, Base, &BaseLength, Ext, &ExtLength, &Check);
    o = 0;
    for (Index = 1; Index < 1000000; Index++) {
        CHAR Prefix[6], Digits[8];
        ULONG PrefixLength = 0, k, d = 0;
        if (Index <= 4 && BaseLength != 0) {
            /* DOCUME~1 .. DOCUME~4 */
            k = Index;
            for (i = 0; i < BaseLength && i < 6; i++) Prefix[PrefixLength++] = Base[i];
        } else {
            /* then two characters and the checksum: DO3F2A~1, ~2, ... */
            k = BaseLength != 0 ? Index - 4 : Index;
            for (i = 0; i < BaseLength && i < 2; i++) Prefix[PrefixLength++] = Base[i];
            Prefix[PrefixLength++] = Hex[(Check >> 12) & 15];
            Prefix[PrefixLength++] = Hex[(Check >> 8) & 15];
            Prefix[PrefixLength++] = Hex[(Check >> 4) & 15];
            Prefix[PrefixLength++] = Hex[Check & 15];
        }
        while (k) { Digits[d++] = (CHAR)('0' + k % 10); k /= 10; }
        TailLength = 0;
        Tail[TailLength++] = '~';
        while (d) Tail[TailLength++] = Digits[--d];
        Keep = PrefixLength < 8 - TailLength ? PrefixLength : 8 - TailLength;
        o = 0;
        for (i = 0; i < Keep; i++) Cand[o++] = Prefix[i];
        for (i = 0; i < TailLength; i++) Cand[o++] = Tail[i];
        if (ExtLength) {
            Cand[o++] = '.';
            for (i = 0; i < ExtLength; i++) Cand[o++] = Ext[i];
        }
        Cand[o] = 0;
        if (UdnFindShort(M, Cand, o) == NULL) {
            break;
        }
    }
    RtlCopyMemory(S->Short, Cand, o + 1);
    S->ShortLength = (UCHAR)o;
    S->Generated = TRUE;
    UdnLinkShort(M, S);
}

static PUDN_SHORT
UdnNewShort (
    PUDN_SHORT_MAP M,
    const UCHAR *Name,
    ULONG Length
    )
{
    PUDN_SHORT S = (PUDN_SHORT)ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(UDN_SHORT, Name) + Length + 1,
                                                     UDN_TAG_INDEX);
    if (S == NULL) {
        return NULL;
    }
    RtlZeroMemory(S, FIELD_OFFSET(UDN_SHORT, Name));
    S->Length = (USHORT)Length;
    RtlCopyMemory(S->Name, Name, Length);
    S->Name[Length] = 0;
    S->LongHash = UdnBytesHash(Name, Length);
    S->NextLong = M->ByLong[S->LongHash & (M->Buckets - 1)];
    M->ByLong[S->LongHash & (M->Buckets - 1)] = S;
    M->Count++;
    return S;
}

static PUDN_SHORT
UdnFindLong (
    PUDN_SHORT_MAP M,
    const UCHAR *Name,
    ULONG Length
    )
{
    ULONG H = UdnBytesHash(Name, Length);
    PUDN_SHORT S;
    for (S = M->ByLong[H & (M->Buckets - 1)]; S != NULL; S = S->NextLong) {
        if (S->LongHash == H && S->Length == Length && RtlCompareMemory(S->Name, Name, Length) == Length) {
            return S;
        }
    }
    return NULL;
}

/* Gives a name added to the map its short name (8.3 itself, or a generated one) */
static VOID
UdnAssign (
    PUDN_SHORT_MAP M,
    PUDN_SHORT S,
    BOOLEAN Only83
    )
{
    UNICODE_STRING U;
    if (!NT_SUCCESS(UdnExtToUnicode(S->Name, S->Length, &U))) {
        return;
    }
    if (UdnIs83(&U, S->Short)) {
        S->ShortLength = (UCHAR)UdnLength(S->Short);
        S->Generated = FALSE;
        UdnLinkShort(M, S);
    } else if (!Only83) {
        UdnGenerate(M, S, &U);
    }
    ExFreePool(U.Buffer);
}

VOID
UdnShortFree (
    PUDN_FCB Dir
    )
{
    PUDN_SHORT_MAP M = (PUDN_SHORT_MAP)Dir->ShortMap;
    ULONG i;
    if (M == NULL) {
        return;
    }
    for (i = 0; i < M->Buckets; i++) {
        while (M->ByLong[i] != NULL) {
            PUDN_SHORT S = M->ByLong[i];
            M->ByLong[i] = S->NextLong;
            ExFreePool(S);
        }
    }
    ExFreePool(M);
    Dir->ShortMap = NULL;
}

/* The map of Dir, read from the directory when there is none; Vcb->ShortMutex held */
static PUDN_SHORT_MAP
UdnShortMap (
    PUDN_VCB Vcb,
    PUDN_FCB Dir
    )
{
    PUDN_SHORT_MAP M = (PUDN_SHORT_MAP)Dir->ShortMap;
    ULONGLONG Blocks, Cookie = 0;
    ULONG Buckets = 64, i, Size;
    PUFX_ENTRY E;
    PUDN_SHORT S, *All = NULL;
    ULONG N = 0, Cap = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    if (M != NULL) {
        return M;
    }
    Blocks = UfxInodeSize(&Vcb->Vol, &Dir->Inode) >> Vcb->Vol.BlockShift;
    while ((ULONGLONG)Buckets < Blocks * 16 && Buckets < 65536) {
        Buckets <<= 1;
    }
    Size = sizeof(UDN_SHORT_MAP) + 2 * Buckets * sizeof(PUDN_SHORT);
    M = (PUDN_SHORT_MAP)ExAllocatePoolWithTag(PagedPool, Size, UDN_TAG_INDEX);
    E = (PUFX_ENTRY)ExAllocatePoolWithTag(PagedPool, sizeof(UFX_ENTRY), UDN_TAG_BUFFER);
    if (M == NULL || E == NULL) {
        if (M) ExFreePool(M);
        if (E) ExFreePool(E);
        return NULL;
    }
    RtlZeroMemory(M, Size);
    M->Buckets = Buckets;
    M->ByLong = (PUDN_SHORT *)(M + 1);
    M->ByShort = M->ByLong + Buckets;
    Dir->ShortMap = M;

    /* every name, in the recorded order */
    for (;;) {
        UdnEngineEnter(Vcb);
        Status = UdnEngineLeave(Vcb, UfxEnum(&Vcb->Vol, Dir->Ino, &Dir->Inode, Cookie, E));
        if (!NT_SUCCESS(Status) || Status == STATUS_NO_MORE_ENTRIES) {
            break;
        }
        Cookie = E->Cookie;
        S = UdnNewShort(M, (const UCHAR *)E->Name, E->NameLength);
        if (S == NULL) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        if (N == Cap) {
            ULONG NewCap = Cap ? Cap * 2 : 64;
            PUDN_SHORT *P = (PUDN_SHORT *)ExAllocatePoolWithTag(PagedPool, NewCap * sizeof(PUDN_SHORT), UDN_TAG_BUFFER);
            if (P == NULL) {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            if (All) {
                RtlCopyMemory(P, All, N * sizeof(PUDN_SHORT));
                ExFreePool(All);
            }
            All = P;
            Cap = NewCap;
        }
        All[N++] = S;
    }
    ExFreePool(E);
    if (Status != STATUS_NO_MORE_ENTRIES && !NT_SUCCESS(Status)) {
        if (All) ExFreePool(All);
        UdnShortFree(Dir);
        return NULL;
    }
    /* the names that are 8.3 themselves first: no generated name may take one */
    for (i = 0; i < N; i++) UdnAssign(M, All[i], TRUE);
    for (i = 0; i < N; i++) if (All[i]->ShortLength == 0) UdnAssign(M, All[i], FALSE);
    if (All) ExFreePool(All);
    return M;
}

VOID
UdnShortAdd (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    const UCHAR *Name,
    ULONG Length
    )
{
    PUDN_SHORT_MAP M;
    (VOID)KeWaitForSingleObject(&Vcb->ShortMutex, Executive, KernelMode, FALSE, NULL);
    M = (PUDN_SHORT_MAP)Dir->ShortMap;
    if (M != NULL && UdnFindLong(M, Name, Length) == NULL) {
        PUDN_SHORT S = UdnNewShort(M, Name, Length);
        if (S == NULL) {
            UdnShortFree(Dir);          /* built again when needed */
        } else {
            UdnAssign(M, S, FALSE);
        }
    }
    KeReleaseMutex(&Vcb->ShortMutex, FALSE);
}

VOID
UdnShortRemove (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    const UCHAR *Name,
    ULONG Length
    )
{
    PUDN_SHORT_MAP M;
    (VOID)KeWaitForSingleObject(&Vcb->ShortMutex, Executive, KernelMode, FALSE, NULL);
    M = (PUDN_SHORT_MAP)Dir->ShortMap;
    if (M != NULL) {
        ULONG H = UdnBytesHash(Name, Length);
        PUDN_SHORT *P, S = NULL;
        for (P = &M->ByLong[H & (M->Buckets - 1)]; *P != NULL; P = &(*P)->NextLong) {
            if ((*P)->LongHash == H && (*P)->Length == Length &&
                RtlCompareMemory((*P)->Name, Name, Length) == Length) {
                S = *P;
                *P = S->NextLong;
                break;
            }
        }
        if (S != NULL) {
            if (S->ShortLength != 0) {
                for (P = &M->ByShort[S->ShortHash & (M->Buckets - 1)]; *P != NULL; P = &(*P)->NextShort) {
                    if (*P == S) {
                        *P = S->NextShort;
                        break;
                    }
                }
            }
            M->Count--;
            ExFreePool(S);
        }
    }
    KeReleaseMutex(&Vcb->ShortMutex, FALSE);
}

/*
 * The generated short name of Name in Dir, as UTF-16 (Short, up to 12
 * characters); *Chars = 0 when the name is 8.3 itself or there is none.
 */
NTSTATUS
UdnShortNameOf (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    const UCHAR *Name,
    ULONG Length,
    PWCHAR Short,
    PULONG Chars
    )
{
    PUDN_SHORT_MAP M;
    PUDN_SHORT S;
    ULONG i;
    *Chars = 0;
    if (!UdnData.ShortNames || Dir == NULL || !UdnIsDcb(Dir)) {
        return STATUS_SUCCESS;
    }
    (VOID)KeWaitForSingleObject(&Vcb->ShortMutex, Executive, KernelMode, FALSE, NULL);
    M = UdnShortMap(Vcb, Dir);
    if (M == NULL) {
        KeReleaseMutex(&Vcb->ShortMutex, FALSE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    S = UdnFindLong(M, Name, Length);
    if (S == NULL) {
        /* a name the map has not seen (added by another way): it is given one now */
        S = UdnNewShort(M, Name, Length);
        if (S != NULL) UdnAssign(M, S, FALSE);
    }
    if (S != NULL && S->Generated) {
        for (i = 0; i < S->ShortLength; i++) Short[i] = (WCHAR)(UCHAR)S->Short[i];
        *Chars = S->ShortLength;
    }
    KeReleaseMutex(&Vcb->ShortMutex, FALSE);
    return STATUS_SUCCESS;
}

/*
 * Is Name the generated short name of an entry of Dir? Long gets that
 * entry's long name (UDN_MAX_NAME + 1 bytes).
 */
BOOLEAN
UdnShortLookup (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    PCUNICODE_STRING Name,
    PUCHAR Long,
    PULONG LongLength
    )
{
    CHAR Upper[13];
    PUDN_SHORT_MAP M;
    PUDN_SHORT S;
    BOOLEAN Found = FALSE;
    ULONG i, Tilde = 0;
    if (!UdnData.ShortNames || !UdnIs83(Name, Upper)) {
        return FALSE;
    }
    for (i = 0; Upper[i]; i++) if (Upper[i] == '~') Tilde++;
    if (Tilde == 0) {
        return FALSE;                   /* every generated name has a ~ */
    }
    (VOID)KeWaitForSingleObject(&Vcb->ShortMutex, Executive, KernelMode, FALSE, NULL);
    M = UdnShortMap(Vcb, Dir);
    if (M != NULL) {
        S = UdnFindShort(M, Upper, UdnLength(Upper));
        if (S != NULL && S->Generated && S->Length <= UDN_MAX_NAME) {
            RtlCopyMemory(Long, S->Name, S->Length);
            Long[S->Length] = 0;
            *LongLength = S->Length;
            Found = TRUE;
        }
    }
    KeReleaseMutex(&Vcb->ShortMutex, FALSE);
    return Found;
}

/* Does Pattern match the short name of Name (in Dir)? For FindFirstFile("DOCUME~1") */
BOOLEAN
UdnShortMatches (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    const UCHAR *Name,
    ULONG Length,
    PUNICODE_STRING Pattern,
    BOOLEAN Wild
    )
{
    WCHAR Short[12];
    ULONG Chars;
    UNICODE_STRING U;
    if (!NT_SUCCESS(UdnShortNameOf(Vcb, Dir, Name, Length, Short, &Chars)) || Chars == 0) {
        return FALSE;
    }
    U.Buffer = Short;
    U.Length = U.MaximumLength = (USHORT)(Chars * sizeof(WCHAR));
    return Wild ? FsRtlIsNameInExpression(Pattern, &U, TRUE, NULL) : RtlEqualUnicodeString(Pattern, &U, TRUE);
}
