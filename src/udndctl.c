/*
 * WINUDF - IRP_MJ_DIRECTORY_CONTROL, and name lookups
 *
 * An enumeration walks the directory's entries in their on-disk order; a
 * handle remembers the byte position after the last entry it returned (the
 * engine's cookie). Entries added or removed in between are seen or not as
 * their position falls. "." and ".." come first (not in the root), as NT
 * expects.
 *
 * Lookups try the exact name (through the htree index when the directory
 * has one), then, unless the caller asked for case sensitivity, any name
 * equal to it without regard to case: small directories are scanned; a big
 * one gets an in-memory index of its upcased names, built on the first such
 * miss and kept up to date as names come and go.
 */

#include "udn.h"

/* ------------------------------------------------------------------ */
/* Case-insensitive name index                                         */
/* ------------------------------------------------------------------ */

#define UDN_INDEX_MIN_BLOCKS    4       /* smaller directories are just scanned */

typedef struct _UDN_NAME_NODE {
    struct _UDN_NAME_NODE *Next;
    ULONG       Hash;
    ULONG       Ino;
    UCHAR       FileType;
    UCHAR       Length;
    UCHAR       Name[1];
} UDN_NAME_NODE, *PUDN_NAME_NODE;

struct _UDN_NAME_INDEX {
    ULONG           Buckets;            /* a power of two */
    ULONG           Count;
    PUDN_NAME_NODE  Table[1];
};

/* FNV-1a over the upcased UTF-16 name */
static ULONG
UdnNameHash (
    PCUNICODE_STRING Name
    )
{
    ULONG H = 2166136261u, i;
    for (i = 0; i < Name->Length / sizeof(WCHAR); i++) {
        WCHAR C = RtlUpcaseUnicodeChar(Name->Buffer[i]);
        H = (H ^ (C & 0xFF)) * 16777619u;
        H = (H ^ (C >> 8)) * 16777619u;
    }
    return H;
}

VOID
UdnIndexFree (
    PUDN_FCB Dir
    )
{
    PUDN_NAME_INDEX X = Dir->NameIndex;
    ULONG i;
    if (X == NULL) {
        return;
    }
    for (i = 0; i < X->Buckets; i++) {
        while (X->Table[i] != NULL) {
            PUDN_NAME_NODE N = X->Table[i];
            X->Table[i] = N->Next;
            ExFreePool(N);
        }
    }
    ExFreePool(X);
    Dir->NameIndex = NULL;
}

static VOID
UdnIndexInsert (
    PUDN_NAME_INDEX X,
    const UCHAR *Name,
    ULONG Length,
    ULONG Ino,
    UCHAR FileType,
    ULONG Hash
    )
{
    PUDN_NAME_NODE N = (PUDN_NAME_NODE)ExAllocatePoolWithTag(PagedPool,
                            FIELD_OFFSET(UDN_NAME_NODE, Name) + Length + 1, UDN_TAG_INDEX);
    if (N == NULL) {
        return;
    }
    N->Hash = Hash;
    N->Ino = Ino;
    N->FileType = FileType;
    N->Length = (UCHAR)Length;
    RtlCopyMemory(N->Name, Name, Length);
    N->Name[Length] = 0;
    N->Next = X->Table[Hash & (X->Buckets - 1)];
    X->Table[Hash & (X->Buckets - 1)] = N;
    X->Count++;
}

VOID
UdnIndexAdd (
    PUDN_FCB Dir,
    const UCHAR *Name,
    ULONG Length,
    ULONG Ino
    )
{
    UNICODE_STRING U;
    UdnShortAdd(Dir->Vcb, Dir, Name, Length);
    if (Dir->NameIndex == NULL || !NT_SUCCESS(UdnExtToUnicode(Name, Length, &U))) {
        return;
    }
    UdnIndexInsert(Dir->NameIndex, Name, Length, Ino, UFX_FT_UNKNOWN, UdnNameHash(&U));
    ExFreePool(U.Buffer);
}

VOID
UdnIndexRemove (
    PUDN_FCB Dir,
    const UCHAR *Name,
    ULONG Length
    )
{
    UNICODE_STRING U;
    PUDN_NAME_NODE *P;
    ULONG Hash;
    UdnShortRemove(Dir->Vcb, Dir, Name, Length);
    if (Dir->NameIndex == NULL || !NT_SUCCESS(UdnExtToUnicode(Name, Length, &U))) {
        return;
    }
    Hash = UdnNameHash(&U);
    ExFreePool(U.Buffer);
    for (P = &Dir->NameIndex->Table[Hash & (Dir->NameIndex->Buckets - 1)]; *P != NULL; P = &(*P)->Next) {
        if ((*P)->Length == Length && RtlCompareMemory((*P)->Name, Name, Length) == Length) {
            PUDN_NAME_NODE N = *P;
            *P = N->Next;
            ExFreePool(N);
            Dir->NameIndex->Count--;
            return;
        }
    }
}

/* Reads every name of the directory into a new index (engine not held) */
static NTSTATUS
UdnIndexBuild (
    PUDN_VCB Vcb,
    PUDN_FCB Dir
    )
{
    ULONGLONG Blocks = UfxInodeSize(&Vcb->Vol, &Dir->Inode) >> Vcb->Vol.BlockShift;
    ULONG Buckets = 256, Size;
    PUDN_NAME_INDEX X;
    PUFX_ENTRY E;
    ULONGLONG Cookie = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    while ((ULONGLONG)Buckets < Blocks * 16 && Buckets < 65536) {
        Buckets <<= 1;
    }
    Size = FIELD_OFFSET(UDN_NAME_INDEX, Table) + Buckets * sizeof(PUDN_NAME_NODE);
    X = (PUDN_NAME_INDEX)ExAllocatePoolWithTag(PagedPool, Size, UDN_TAG_INDEX);
    E = (PUFX_ENTRY)ExAllocatePoolWithTag(PagedPool, sizeof(UFX_ENTRY), UDN_TAG_BUFFER);
    if (X == NULL || E == NULL) {
        if (X) ExFreePool(X);
        if (E) ExFreePool(E);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(X, Size);
    X->Buckets = Buckets;

    for (;;) {
        UNICODE_STRING U;
        UdnEngineEnter(Vcb);
        Status = UdnEngineLeave(Vcb, UfxEnum(&Vcb->Vol, Dir->Ino, &Dir->Inode, Cookie, E));
        if (Status == STATUS_NO_MORE_ENTRIES) {
            Status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(Status)) {
            break;
        }
        Cookie = E->Cookie;
        if (NT_SUCCESS(UdnExtToUnicode((const UCHAR *)E->Name, E->NameLength, &U))) {
            UdnIndexInsert(X, (const UCHAR *)E->Name, E->NameLength, E->Inode, E->FileType, UdnNameHash(&U));
            ExFreePool(U.Buffer);
        }
    }
    ExFreePool(E);
    if (!NT_SUCCESS(Status)) {
        Dir->NameIndex = X;
        UdnIndexFree(Dir);
        return Status;
    }
    Dir->NameIndex = X;
    return STATUS_SUCCESS;
}

/*
 * Looks Name up in directory Dir: the exact name first, then (unless
 * CaseSensitive) a name equal to it without regard to case. Entry gets the
 * name as stored. STATUS_OBJECT_NAME_NOT_FOUND when there is none.
 */
static NTSTATUS
UdnLookupLong (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    PCUNICODE_STRING Name,
    BOOLEAN CaseSensitive,
    PUFX_ENTRY Entry
    )
{
    UCHAR Bytes[UDN_MAX_NAME + 1];
    ULONG Length;
    NTSTATUS Status;

    Status = UdnUnicodeToExt(Name, Bytes, &Length);
    if (!NT_SUCCESS(Status)) {
        return STATUS_OBJECT_NAME_INVALID;
    }

    UdnEngineEnter(Vcb);
    Status = UdnEngineLeave(Vcb, UfxLookup(&Vcb->Vol, Dir->Ino, &Dir->Inode, (const char *)Bytes, Length, Entry));
    if (Status != UFX_NOT_FOUND) {
        return Status;
    }
    if (CaseSensitive) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    if ((UfxInodeSize(&Vcb->Vol, &Dir->Inode) >> Vcb->Vol.BlockShift) < UDN_INDEX_MIN_BLOCKS) {

        /* small: scan */
        ULONGLONG Cookie = 0;
        for (;;) {
            UNICODE_STRING U;
            BOOLEAN Equal;
            UdnEngineEnter(Vcb);
            Status = UdnEngineLeave(Vcb, UfxEnum(&Vcb->Vol, Dir->Ino, &Dir->Inode, Cookie, Entry));
            if (Status == STATUS_NO_MORE_ENTRIES) {
                return STATUS_OBJECT_NAME_NOT_FOUND;
            }
            if (!NT_SUCCESS(Status)) {
                return Status;
            }
            Cookie = Entry->Cookie;
            if (!NT_SUCCESS(UdnExtToUnicode((const UCHAR *)Entry->Name, Entry->NameLength, &U))) {
                continue;
            }
            Equal = RtlEqualUnicodeString(&U, Name, TRUE);
            ExFreePool(U.Buffer);
            if (Equal) {
                return STATUS_SUCCESS;
            }
        }
    }

    if (Dir->NameIndex == NULL) {
        Status = UdnIndexBuild(Vcb, Dir);
        if (!NT_SUCCESS(Status)) {
            return Status;
        }
    }
    {
        ULONG Hash = UdnNameHash(Name);
        PUDN_NAME_NODE N;
        for (N = Dir->NameIndex->Table[Hash & (Dir->NameIndex->Buckets - 1)]; N != NULL; N = N->Next) {
            UNICODE_STRING U;
            BOOLEAN Equal;
            if (N->Hash != Hash || !NT_SUCCESS(UdnExtToUnicode(N->Name, N->Length, &U))) {
                continue;
            }
            Equal = RtlEqualUnicodeString(&U, Name, TRUE);
            ExFreePool(U.Buffer);
            if (Equal) {
                /* confirm on the disk (and get the stored file type) */
                UdnEngineEnter(Vcb);
                Status = UdnEngineLeave(Vcb, UfxLookup(&Vcb->Vol, Dir->Ino, &Dir->Inode,
                                                       (const char *)N->Name, N->Length, Entry));
                return (Status == UFX_NOT_FOUND) ? STATUS_OBJECT_NAME_NOT_FOUND : Status;
            }
        }
    }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS
UdnLookupName (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    PCUNICODE_STRING Name,
    BOOLEAN CaseSensitive,
    PUFX_ENTRY Entry
    )
{
    UCHAR Long[UDN_MAX_NAME + 1];
    ULONG LongLength;
    NTSTATUS Status = UdnLookupLong(Vcb, Dir, Name, CaseSensitive, Entry);

    /* not a name on the disk: perhaps the 8.3 name of one */
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND && UdnShortLookup(Vcb, Dir, Name, Long, &LongLength)) {
        UdnEngineEnter(Vcb);
        Status = UdnEngineLeave(Vcb, UfxLookup(&Vcb->Vol, Dir->Ino, &Dir->Inode, (const char *)Long, LongLength, Entry));
        if (Status == UFX_NOT_FOUND) {
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
        }
    }
    return Status;
}

/* ------------------------------------------------------------------ */
/* Symbolic links in listings                                          */
/* ------------------------------------------------------------------ */

/*
 * The inode a symbolic link (in directory DirIno) ends at, walking its
 * target with exact names; FALSE when it does not resolve. Engine held.
 */
static BOOLEAN
UdnResolveLink (
    PUDN_VCB Vcb,
    ULONG DirIno,
    ULONG LinkIno,
    PULONG TargetIno,
    PUFX_INODE Target
    )
{
    UCHAR *Path;
    ULONG Len = 0, Hops = 0, Ino = LinkIno, Dir = DirIno;
    UFX_INODE Inode, DirInode;
    BOOLEAN Ok = FALSE;

    Path = (UCHAR *)ExAllocatePoolWithTag(PagedPool, 4096, UDN_TAG_NAME);
    if (Path == NULL) {
        return FALSE;
    }
    if (!NT_SUCCESS(UfxReadInode(&Vcb->Vol, Ino, &Inode))) {
        goto out;
    }
    while ((Inode.Mode & UFX_S_IFMT) == UFX_S_IFLNK) {
        ULONG i = 0, Start;
        if (++Hops > UDN_MAX_LINK_DEPTH ||
            !NT_SUCCESS(UfxReadLink(&Vcb->Vol, Ino, &Inode, (char *)Path, 4096, &Len)) || Len == 0) {
            goto out;
        }
        if (Path[0] == '/') {
            Dir = UFX_ROOT_INO;
        }
        Ino = Dir;
        while (i < Len) {
            UFX_ENTRY E;
            while (i < Len && Path[i] == '/') i++;
            for (Start = i; i < Len && Path[i] != '/'; i++) { ; }
            if (i == Start) break;
            if (!NT_SUCCESS(UfxReadInode(&Vcb->Vol, Ino, &DirInode)) ||
                (DirInode.Mode & UFX_S_IFMT) != UFX_S_IFDIR) {
                goto out;
            }
            if (i - Start == 1 && Path[Start] == '.') {
                continue;
            }
            if (i - Start == 2 && Path[Start] == '.' && Path[Start + 1] == '.') {
                if (!NT_SUCCESS(UfxGetParent(&Vcb->Vol, Ino, &DirInode, &Ino))) goto out;
                continue;
            }
            if (!NT_SUCCESS(UfxLookup(&Vcb->Vol, Ino, &DirInode, (const char *)Path + Start, i - Start, &E))) {
                goto out;
            }
            Dir = Ino;
            Ino = E.Inode;
            if (!NT_SUCCESS(UfxReadInode(&Vcb->Vol, Ino, &Inode))) goto out;
            if ((Inode.Mode & UFX_S_IFMT) == UFX_S_IFLNK && i < Len) {
                break;                  /* a link inside the path: resolve it first */
            }
        }
        if (!NT_SUCCESS(UfxReadInode(&Vcb->Vol, Ino, &Inode))) goto out;
        if ((Inode.Mode & UFX_S_IFMT) == UFX_S_IFLNK && i < Len) {
            goto out;                   /* nested mid-path links: not followed in listings */
        }
    }
    *TargetIno = Ino;
    *Target = Inode;
    Ok = TRUE;
out:
    ExFreePool(Path);
    return Ok;
}

/* ------------------------------------------------------------------ */
/* IRP_MN_QUERY_DIRECTORY                                              */
/* ------------------------------------------------------------------ */

typedef struct _UDN_LIST_ENTRY {
    LARGE_INTEGER   CreationTime;
    LARGE_INTEGER   LastAccessTime;
    LARGE_INTEGER   LastWriteTime;
    LARGE_INTEGER   ChangeTime;
    LARGE_INTEGER   EndOfFile;
    LARGE_INTEGER   AllocationSize;
    ULONG           Attributes;
    ULONG           EaSize;
    ULONG           FileIndex;
    ULONG           ShortLength;    /* characters */
    WCHAR           Short[12];
    UNICODE_STRING  Name;
} UDN_LIST_ENTRY, *PUDN_LIST_ENTRY;

/*
 * The classes Windows XP and later ask for (Explorer, cmd, 7-Zip, Steam ...),
 * declared here: not every set of headers has them.
 */
#define UDN_FILE_ID_BOTH_DIR            37
#define UDN_FILE_ID_FULL_DIR            38
#define UDN_FILE_ID_EXTD_DIR            60
#define UDN_FILE_ID_EXTD_BOTH_DIR       63

typedef struct _UDN_ID_FULL_DIR {
    ULONG           NextEntryOffset;
    ULONG           FileIndex;
    LARGE_INTEGER   CreationTime;
    LARGE_INTEGER   LastAccessTime;
    LARGE_INTEGER   LastWriteTime;
    LARGE_INTEGER   ChangeTime;
    LARGE_INTEGER   EndOfFile;
    LARGE_INTEGER   AllocationSize;
    ULONG           FileAttributes;
    ULONG           FileNameLength;
    ULONG           EaSize;
    LARGE_INTEGER   FileId;
    WCHAR           FileName[1];
} UDN_ID_FULL_DIR, *PUDN_ID_FULL_DIR;

typedef struct _UDN_ID_BOTH_DIR {
    ULONG           NextEntryOffset;
    ULONG           FileIndex;
    LARGE_INTEGER   CreationTime;
    LARGE_INTEGER   LastAccessTime;
    LARGE_INTEGER   LastWriteTime;
    LARGE_INTEGER   ChangeTime;
    LARGE_INTEGER   EndOfFile;
    LARGE_INTEGER   AllocationSize;
    ULONG           FileAttributes;
    ULONG           FileNameLength;
    ULONG           EaSize;
    CCHAR           ShortNameLength;
    WCHAR           ShortName[12];
    LARGE_INTEGER   FileId;
    WCHAR           FileName[1];
} UDN_ID_BOTH_DIR, *PUDN_ID_BOTH_DIR;

typedef struct _UDN_ID_EXTD_DIR {
    ULONG           NextEntryOffset;
    ULONG           FileIndex;
    LARGE_INTEGER   CreationTime;
    LARGE_INTEGER   LastAccessTime;
    LARGE_INTEGER   LastWriteTime;
    LARGE_INTEGER   ChangeTime;
    LARGE_INTEGER   EndOfFile;
    LARGE_INTEGER   AllocationSize;
    ULONG           FileAttributes;
    ULONG           FileNameLength;
    ULONG           EaSize;
    ULONG           ReparsePointTag;
    UCHAR           FileId[16];
    WCHAR           FileName[1];
} UDN_ID_EXTD_DIR, *PUDN_ID_EXTD_DIR;

typedef struct _UDN_ID_EXTD_BOTH_DIR {
    ULONG           NextEntryOffset;
    ULONG           FileIndex;
    LARGE_INTEGER   CreationTime;
    LARGE_INTEGER   LastAccessTime;
    LARGE_INTEGER   LastWriteTime;
    LARGE_INTEGER   ChangeTime;
    LARGE_INTEGER   EndOfFile;
    LARGE_INTEGER   AllocationSize;
    ULONG           FileAttributes;
    ULONG           FileNameLength;
    ULONG           EaSize;
    ULONG           ReparsePointTag;
    UCHAR           FileId[16];
    CCHAR           ShortNameLength;
    WCHAR           ShortName[12];
    WCHAR           FileName[1];
} UDN_ID_EXTD_BOTH_DIR, *PUDN_ID_EXTD_BOTH_DIR;

/* the same identity FileInternalInformation gives */
#define UDN_SET_ID128(P, Ino) do { RtlZeroMemory((P), 16); *(PULONG)(P) = (Ino); } while (0)

static VOID
UdnListFromDcb (
    PUDN_FCB Dcb,
    PUDN_LIST_ENTRY List,
    PWSTR Name,
    USHORT NameLength
    )
{
    RtlZeroMemory(List, sizeof(UDN_LIST_ENTRY));

    if (Dcb != NULL) {
        List->CreationTime = Dcb->CreationTime;
        List->LastAccessTime = Dcb->LastAccessTime;
        List->LastWriteTime = Dcb->LastWriteTime;
        List->ChangeTime = Dcb->ChangeTime;
    }

    List->Attributes = FILE_ATTRIBUTE_DIRECTORY;
    List->Name.Buffer = Name;
    List->Name.Length = NameLength;
    List->Name.MaximumLength = NameLength;
}

static VOID
UdnListFromInode (
    PUDN_VCB Vcb,
    PUFX_INODE I,
    PUDN_LIST_ENTRY List
    )
{
    LONGLONG Size = (LONGLONG)UfxInodeSize(&Vcb->Vol, I);
    BOOLEAN Big = (BOOLEAN)(Vcb->Vol.InodeSize > UFX_GOOD_OLD_INODE_SIZE);
    ULONG Extra = Big ? I->ExtraIsize : 0;

    List->LastWriteTime = UdnToNtTime(I->Mtime, Extra >= 12 ? I->MtimeExtra : 0);
    List->LastAccessTime = UdnToNtTime(I->Atime, Extra >= 16 ? I->AtimeExtra : 0);
    List->ChangeTime = UdnToNtTime(I->Ctime, Extra >= 8 ? I->CtimeExtra : 0);
    if (Extra >= 20 && I->Crtime != 0) {
        List->CreationTime = UdnToNtTime(I->Crtime, Extra >= 24 ? I->CrtimeExtra : 0);
    } else {
        List->CreationTime = List->LastWriteTime.QuadPart < List->ChangeTime.QuadPart ?
                             List->LastWriteTime : List->ChangeTime;
    }
    if ((I->Mode & UFX_S_IFMT) != UFX_S_IFDIR) {
        List->EndOfFile.QuadPart = Size;
        List->AllocationSize.QuadPart = (LONGLONG)UfxInodeBlocks(&Vcb->Vol, I) << UDN_SECTOR_SHIFT;
    }
}

static VOID
UdnListFromEntry (
    PUDN_VCB Vcb,
    PUDN_FCB Dir,
    PUFX_ENTRY Entry,
    PUDN_LIST_ENTRY List,
    BOOLEAN WantEaSize
    )
{
    PUDN_FCB Fcb;
    UFX_INODE Inode;
    ULONG Ino = Entry->Inode, Dos = 0;

    RtlZeroMemory(List, FIELD_OFFSET(UDN_LIST_ENTRY, Name));
    List->FileIndex = Entry->Inode;

    /* An open file's inode may lag behind its FCB */
    Fcb = UdnFindFcbByIno(Vcb, Ino, FALSE);
    if (Fcb != NULL && !(Fcb->FcbState & FCB_STATE_SYMLINK)) {
        List->CreationTime = Fcb->CreationTime;
        List->LastAccessTime = Fcb->LastAccessTime;
        List->LastWriteTime = Fcb->LastWriteTime;
        List->ChangeTime = Fcb->ChangeTime;
        List->Attributes = UdnComputeAttributes(Vcb, &Fcb->Inode, (const UCHAR *)Entry->Name,
                                                Entry->NameLength, Fcb->DosAttributes);
        if (UdnIsFcb(Fcb)) {
            List->EndOfFile = Fcb->Header.FileSize;
            List->AllocationSize.QuadPart = (LONGLONG)UfxInodeBlocks(&Vcb->Vol, &Fcb->Inode) << UDN_SECTOR_SHIFT;
        }
        if (WantEaSize) {
            List->EaSize = UdnNtEaSize(Vcb, Fcb);
        }
        return;
    }

    UdnEngineEnter(Vcb);
    if (!NT_SUCCESS(UfxReadInode(&Vcb->Vol, Ino, &Inode))) {
        (VOID)UdnEngineLeave(Vcb, STATUS_SUCCESS);
        List->Attributes = FILE_ATTRIBUTE_SYSTEM;
        return;
    }
    if ((Inode.Mode & UFX_S_IFMT) == UFX_S_IFLNK && UdnData.FollowLinks) {
        /* shown as what it points to (a link to a directory is a directory) */
        ULONG TIno;
        UFX_INODE Target;
        if (UdnResolveLink(Vcb, Dir->Ino, Ino, &TIno, &Target)) {
            Ino = TIno;
            Inode = Target;
        }
    }
    Dos = UdnLoadDosAttributes(Vcb, Ino, &Inode);
    (VOID)UdnEngineLeave(Vcb, STATUS_SUCCESS);

    UdnListFromInode(Vcb, &Inode, List);
    List->Attributes = UdnComputeAttributes(Vcb, &Inode, (const UCHAR *)Entry->Name, Entry->NameLength, Dos);
    if (WantEaSize && (Inode.FileAclLo != 0 || Vcb->Vol.InodeSize > UFX_GOOD_OLD_INODE_SIZE)) {
        UDN_FCB Temp;
        RtlZeroMemory(&Temp, FIELD_OFFSET(UDN_FCB, Name));
        Temp.Ino = Ino;
        Temp.Inode = Inode;
        List->EaSize = UdnNtEaSize(Vcb, &Temp);
    }
}

static ULONG
UdnListBaseLength (
    FILE_INFORMATION_CLASS Class
    )
{
    switch ((ULONG)Class) {
    case FileDirectoryInformation:
        return FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName);
    case FileFullDirectoryInformation:
        return FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName);
    case FileBothDirectoryInformation:
        return FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName);
    case FileNamesInformation:
        return FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName);
    case UDN_FILE_ID_FULL_DIR:
        return FIELD_OFFSET(UDN_ID_FULL_DIR, FileName);
    case UDN_FILE_ID_BOTH_DIR:
        return FIELD_OFFSET(UDN_ID_BOTH_DIR, FileName);
    case UDN_FILE_ID_EXTD_DIR:
        return FIELD_OFFSET(UDN_ID_EXTD_DIR, FileName);
    case UDN_FILE_ID_EXTD_BOTH_DIR:
        return FIELD_OFFSET(UDN_ID_EXTD_BOTH_DIR, FileName);
    default:
        return 0;
    }
}

static ULONG
UdnFillListEntry (
    FILE_INFORMATION_CLASS Class,
    PUCHAR Buffer,
    ULONG Room,
    PUDN_LIST_ENTRY List
    )
{
    PFILE_DIRECTORY_INFORMATION Dir;
    PFILE_FULL_DIR_INFORMATION Full;
    PFILE_BOTH_DIR_INFORMATION Both;
    PFILE_NAMES_INFORMATION Names;
    ULONG Base = UdnListBaseLength(Class);
    ULONG Copy;

    RtlZeroMemory(Buffer, Base);

    Copy = List->Name.Length;
    if (Copy > Room - Base) {
        Copy = Room - Base;
    }

    switch ((ULONG)Class) {

    case FileDirectoryInformation:
        Dir = (PFILE_DIRECTORY_INFORMATION)Buffer;
        Dir->FileIndex = List->FileIndex;
        Dir->CreationTime = List->CreationTime;
        Dir->LastAccessTime = List->LastAccessTime;
        Dir->LastWriteTime = List->LastWriteTime;
        Dir->ChangeTime = List->ChangeTime;
        Dir->EndOfFile = List->EndOfFile;
        Dir->AllocationSize = List->AllocationSize;
        Dir->FileAttributes = List->Attributes;
        Dir->FileNameLength = List->Name.Length;
        RtlCopyMemory(Dir->FileName, List->Name.Buffer, Copy);
        break;

    case FileFullDirectoryInformation:
        Full = (PFILE_FULL_DIR_INFORMATION)Buffer;
        Full->FileIndex = List->FileIndex;
        Full->CreationTime = List->CreationTime;
        Full->LastAccessTime = List->LastAccessTime;
        Full->LastWriteTime = List->LastWriteTime;
        Full->ChangeTime = List->ChangeTime;
        Full->EndOfFile = List->EndOfFile;
        Full->AllocationSize = List->AllocationSize;
        Full->FileAttributes = List->Attributes;
        Full->EaSize = List->EaSize;
        Full->FileNameLength = List->Name.Length;
        RtlCopyMemory(Full->FileName, List->Name.Buffer, Copy);
        break;

    case FileBothDirectoryInformation:
        Both = (PFILE_BOTH_DIR_INFORMATION)Buffer;
        Both->FileIndex = List->FileIndex;
        Both->CreationTime = List->CreationTime;
        Both->LastAccessTime = List->LastAccessTime;
        Both->LastWriteTime = List->LastWriteTime;
        Both->ChangeTime = List->ChangeTime;
        Both->EndOfFile = List->EndOfFile;
        Both->AllocationSize = List->AllocationSize;
        Both->FileAttributes = List->Attributes;
        Both->EaSize = List->EaSize;
        Both->FileNameLength = List->Name.Length;
        Both->ShortNameLength = (CCHAR)(List->ShortLength * sizeof(WCHAR));
        RtlCopyMemory(Both->ShortName, List->Short, List->ShortLength * sizeof(WCHAR));
        RtlCopyMemory(Both->FileName, List->Name.Buffer, Copy);
        break;

    case UDN_FILE_ID_FULL_DIR: {
        PUDN_ID_FULL_DIR I = (PUDN_ID_FULL_DIR)Buffer;
        I->FileIndex = List->FileIndex;
        I->CreationTime = List->CreationTime;
        I->LastAccessTime = List->LastAccessTime;
        I->LastWriteTime = List->LastWriteTime;
        I->ChangeTime = List->ChangeTime;
        I->EndOfFile = List->EndOfFile;
        I->AllocationSize = List->AllocationSize;
        I->FileAttributes = List->Attributes;
        I->EaSize = List->EaSize;
        I->FileId.QuadPart = List->FileIndex;
        I->FileNameLength = List->Name.Length;
        RtlCopyMemory(I->FileName, List->Name.Buffer, Copy);
        break;
    }

    case UDN_FILE_ID_BOTH_DIR: {
        PUDN_ID_BOTH_DIR I = (PUDN_ID_BOTH_DIR)Buffer;
        I->FileIndex = List->FileIndex;
        I->CreationTime = List->CreationTime;
        I->LastAccessTime = List->LastAccessTime;
        I->LastWriteTime = List->LastWriteTime;
        I->ChangeTime = List->ChangeTime;
        I->EndOfFile = List->EndOfFile;
        I->AllocationSize = List->AllocationSize;
        I->FileAttributes = List->Attributes;
        I->EaSize = List->EaSize;
        I->ShortNameLength = (CCHAR)(List->ShortLength * sizeof(WCHAR));
        RtlCopyMemory(I->ShortName, List->Short, List->ShortLength * sizeof(WCHAR));
        I->FileId.QuadPart = List->FileIndex;
        I->FileNameLength = List->Name.Length;
        RtlCopyMemory(I->FileName, List->Name.Buffer, Copy);
        break;
    }

    case UDN_FILE_ID_EXTD_DIR: {
        PUDN_ID_EXTD_DIR I = (PUDN_ID_EXTD_DIR)Buffer;
        I->FileIndex = List->FileIndex;
        I->CreationTime = List->CreationTime;
        I->LastAccessTime = List->LastAccessTime;
        I->LastWriteTime = List->LastWriteTime;
        I->ChangeTime = List->ChangeTime;
        I->EndOfFile = List->EndOfFile;
        I->AllocationSize = List->AllocationSize;
        I->FileAttributes = List->Attributes;
        I->EaSize = List->EaSize;
        UDN_SET_ID128(I->FileId, List->FileIndex);
        I->FileNameLength = List->Name.Length;
        RtlCopyMemory(I->FileName, List->Name.Buffer, Copy);
        break;
    }

    case UDN_FILE_ID_EXTD_BOTH_DIR: {
        PUDN_ID_EXTD_BOTH_DIR I = (PUDN_ID_EXTD_BOTH_DIR)Buffer;
        I->FileIndex = List->FileIndex;
        I->CreationTime = List->CreationTime;
        I->LastAccessTime = List->LastAccessTime;
        I->LastWriteTime = List->LastWriteTime;
        I->ChangeTime = List->ChangeTime;
        I->EndOfFile = List->EndOfFile;
        I->AllocationSize = List->AllocationSize;
        I->FileAttributes = List->Attributes;
        I->EaSize = List->EaSize;
        UDN_SET_ID128(I->FileId, List->FileIndex);
        I->ShortNameLength = (CCHAR)(List->ShortLength * sizeof(WCHAR));
        RtlCopyMemory(I->ShortName, List->Short, List->ShortLength * sizeof(WCHAR));
        I->FileNameLength = List->Name.Length;
        RtlCopyMemory(I->FileName, List->Name.Buffer, Copy);
        break;
    }

    case FileNamesInformation:
        Names = (PFILE_NAMES_INFORMATION)Buffer;
        Names->FileIndex = List->FileIndex;
        Names->FileNameLength = List->Name.Length;
        RtlCopyMemory(Names->FileName, List->Name.Buffer, Copy);
        break;

    default:
        break;
    }

    return Copy;
}

static BOOLEAN
UdnListMatches (
    PUDN_CCB Ccb,
    PUNICODE_STRING Name
    )
{
    if (Ccb->Flags & CCB_FLAG_MATCH_ALL) {
        return TRUE;
    }

    if (Ccb->Flags & CCB_FLAG_WILDCARD) {
        return FsRtlIsNameInExpression(&Ccb->Pattern, Name, TRUE, NULL);
    }

    return RtlEqualUnicodeString(&Ccb->Pattern, Name, TRUE);
}

static NTSTATUS
UdnSetPattern (
    PUDN_CCB Ccb,
    PUNICODE_STRING FileName
    )
{
    UNICODE_STRING Pattern;
    NTSTATUS Status;

    if (Ccb->Pattern.Buffer != NULL) {
        ExFreePool(Ccb->Pattern.Buffer);
        RtlZeroMemory(&Ccb->Pattern, sizeof(UNICODE_STRING));
    }

    Ccb->Flags &= ~(CCB_FLAG_WILDCARD | CCB_FLAG_MATCH_ALL);

    if (FileName == NULL || FileName->Length == 0 ||
        (FileName->Length == sizeof(WCHAR) && FileName->Buffer[0] == L'*')) {

        Ccb->Flags |= CCB_FLAG_MATCH_ALL | CCB_FLAG_PATTERN_SET;
        return STATUS_SUCCESS;
    }

    Pattern.Buffer = (PWSTR)ExAllocatePoolWithTag(PagedPool, FileName->Length, UDN_TAG_NAME);
    if (Pattern.Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Pattern.Length = 0;
    Pattern.MaximumLength = FileName->Length;

    Status = RtlUpcaseUnicodeString(&Pattern, FileName, FALSE);
    if (!NT_SUCCESS(Status)) {
        ExFreePool(Pattern.Buffer);
        return Status;
    }

    Ccb->Pattern = Pattern;

    if (FsRtlDoesNameContainWildCards(&Ccb->Pattern)) {
        Ccb->Flags |= CCB_FLAG_WILDCARD;
    }

    Ccb->Flags |= CCB_FLAG_PATTERN_SET;
    return STATUS_SUCCESS;
}

static NTSTATUS
UdnQueryDirectory (
    PUDN_IRP_CONTEXT Ctx,
    PUDN_FCB Dcb,
    PUDN_CCB Ccb
    )
{
    PUDN_VCB Vcb = Dcb->Vcb;
    PIRP Irp = Ctx->Irp;
    PIO_STACK_LOCATION IrpSp = Ctx->IrpSp;
    FILE_INFORMATION_CLASS Class;
    PUNICODE_STRING FileName;
    ULONG Length;
    PUCHAR Buffer;
    PUCHAR Out = NULL;
    ULONG Base;
    ULONG EntryLength;
    ULONG Room;
    ULONG Copied;
    ULONG NextOffset = 0;
    ULONG LastOffset = 0;
    ULONG Returned = 0;
    ULONG Information = 0;
    ULONGLONG NextCookie = 0;
    BOOLEAN InitialQuery = FALSE;
    BOOLEAN IsRoot = (BOOLEAN)(Dcb->ParentDcb == NULL);
    BOOLEAN WantEaSize;
    BOOLEAN WantShort;
    BOOLEAN FromEntry;
    BOOLEAN Matched;
    UDN_LIST_ENTRY List;
    PUFX_ENTRY Entry = NULL;
    UNICODE_STRING Name;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(&Name, sizeof(Name));

    Class    = UdnXSp(IrpSp)->Parameters.QueryDirectory.FileInformationClass;
    FileName = (PUNICODE_STRING)UdnXSp(IrpSp)->Parameters.QueryDirectory.FileName;
    Length   = UdnXSp(IrpSp)->Parameters.QueryDirectory.Length;

    Base = UdnListBaseLength(Class);
    if (Base == 0) {
        return STATUS_INVALID_INFO_CLASS;
    }

    if (Length < Base) {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    WantShort = (BOOLEAN)(Class == FileBothDirectoryInformation ||
                          Class == UDN_FILE_ID_BOTH_DIR ||
                          Class == UDN_FILE_ID_EXTD_BOTH_DIR);
    WantEaSize = (BOOLEAN)(WantShort ||
                           Class == FileFullDirectoryInformation ||
                           Class == UDN_FILE_ID_FULL_DIR ||
                           Class == UDN_FILE_ID_EXTD_DIR);

    Buffer = (PUCHAR)UdnMapUserBuffer(Irp);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Built here and copied out at the end: the caller's buffer may fault */
    Out = (PUCHAR)ExAllocatePoolWithTag(PagedPool, Length, UDN_TAG_BUFFER);
    Entry = (PUFX_ENTRY)ExAllocatePoolWithTag(PagedPool, sizeof(UFX_ENTRY), UDN_TAG_BUFFER);
    if (Out == NULL || Entry == NULL) {
        if (Out != NULL) ExFreePool(Out);
        if (Entry != NULL) ExFreePool(Entry);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    (VOID)ExAcquireResourceSharedLite(&Vcb->Resource, TRUE);
    (VOID)ExAcquireResourceExclusiveLite(&Dcb->Resource, TRUE);

    __try {

        Status = UdnVerifyVcb(Ctx, Vcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        if (Dcb->FcbState & FCB_STATE_DELETED) {
            Status = STATUS_FILE_DELETED;
            __leave;
        }

        if (!(Ccb->Flags & CCB_FLAG_PATTERN_SET) ||
            ((IrpSp->Flags & SL_RESTART_SCAN) && FileName != NULL && FileName->Length != 0)) {

            /* The caller's name lives in its buffer */
            UNICODE_STRING Captured;
            RtlZeroMemory(&Captured, sizeof(Captured));
            Status = STATUS_SUCCESS;

            if (FileName != NULL && FileName->Length != 0) {
                Captured.Buffer = (PWSTR)ExAllocatePoolWithTag(PagedPool, FileName->Length, UDN_TAG_NAME);
                if (Captured.Buffer == NULL) {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    __leave;
                }
                Status = UdnSafeCopy(Captured.Buffer, FileName->Buffer, FileName->Length);
                if (NT_SUCCESS(Status)) {
                    Captured.Length = Captured.MaximumLength = FileName->Length;
                }
            }

            if (NT_SUCCESS(Status)) {
                Status = UdnSetPattern(Ccb, Captured.Length ? &Captured : NULL);
            }
            if (Captured.Buffer != NULL) {
                ExFreePool(Captured.Buffer);
            }
            if (!NT_SUCCESS(Status)) {
                __leave;
            }

            InitialQuery = TRUE;
            Ccb->QueryState = 0;
            Ccb->Cookie = 0;
        }

        if (IrpSp->Flags & SL_RESTART_SCAN) {
            Ccb->QueryState = 0;
            Ccb->Cookie = 0;
        }

        if (IsRoot && Ccb->QueryState < 2) {
            Ccb->QueryState = 2;
        }

        for (;;) {

            FromEntry = FALSE;

            if (Ccb->QueryState == 0) {

                UdnListFromDcb(Dcb, &List, L".", sizeof(WCHAR));

            } else if (Ccb->QueryState == 1) {

                UdnListFromDcb(Dcb->ParentDcb, &List, L"..", 2 * sizeof(WCHAR));

            } else {

                UdnEngineEnter(Vcb);
                Status = UdnEngineLeave(Vcb, UfxEnum(&Vcb->Vol, Dcb->Ino, &Dcb->Inode, Ccb->Cookie, Entry));

                if (Status == STATUS_NO_MORE_ENTRIES) {
                    Status = STATUS_SUCCESS;
                    break;
                }
                if (!NT_SUCCESS(Status)) {
                    break;
                }
                NextCookie = Entry->Cookie;

                if (Name.Buffer != NULL) {
                    ExFreePool(Name.Buffer);
                    Name.Buffer = NULL;
                }
                Status = UdnExtToUnicode((const UCHAR *)Entry->Name, Entry->NameLength, &Name);
                if (!NT_SUCCESS(Status)) {
                    break;
                }

                List.Name = Name;
                FromEntry = TRUE;
            }

            Matched = UdnListMatches(Ccb, &List.Name);
            if (!Matched && FromEntry) {
                /* "DOCUME~1", "*.HTM" match by the 8.3 name as well */
                Matched = UdnShortMatches(Vcb, Dcb, (const UCHAR *)Entry->Name, Entry->NameLength, &Ccb->Pattern,
                                          (BOOLEAN)((Ccb->Flags & CCB_FLAG_WILDCARD) != 0));
            }
            if (!Matched) {
                goto Consumed;
            }

            List.ShortLength = 0;
            if (FromEntry) {
                UdnListFromEntry(Vcb, Dcb, Entry, &List, WantEaSize);
                if (WantShort) {
                    (VOID)UdnShortNameOf(Vcb, Dcb, (const UCHAR *)Entry->Name, Entry->NameLength,
                                         List.Short, &List.ShortLength);
                }
            }

            EntryLength = Base + List.Name.Length;
            Room = Length - NextOffset;

            if (NextOffset + Base > Length || (Returned != 0 && EntryLength > Room)) {
                /* Not consumed: the next call starts here */
                if (Returned == 0) {
                    Status = STATUS_BUFFER_OVERFLOW;
                }
                break;
            }

            if (Returned != 0) {
                *(PULONG)(Out + LastOffset) = NextOffset - LastOffset;
            }

            Copied = UdnFillListEntry(Class, Out + NextOffset, Room, &List);

            Returned++;
            LastOffset = NextOffset;
            Information = NextOffset + Base + Copied;

            if (Copied < List.Name.Length) {
                /* Partly returned; NT moves on all the same */
                Status = STATUS_BUFFER_OVERFLOW;
            }

        Consumed:
            if (Ccb->QueryState < 2) {
                Ccb->QueryState++;
            } else {
                Ccb->Cookie = NextCookie;
            }

            if (!Matched) {
                continue;
            }

            if (Status == STATUS_BUFFER_OVERFLOW) {
                break;
            }

            if (IrpSp->Flags & SL_RETURN_SINGLE_ENTRY) {
                break;
            }

            NextOffset = (Information + 7) & ~7UL;

            if (NextOffset >= Length) {
                break;
            }
        }

        if (Returned == 0 && NT_SUCCESS(Status)) {
            Status = InitialQuery ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
        }

        if (Returned != 0) {
            NTSTATUS Copy = UdnSafeCopy(Buffer, Out, Information);
            if (!NT_SUCCESS(Copy)) {
                Status = Copy;
                Information = 0;
            }
        }

        Irp->IoStatus.Information = Information;

    } __finally {

        if (Name.Buffer != NULL) {
            ExFreePool(Name.Buffer);
        }
        ExFreePool(Entry);
        ExFreePool(Out);
        UdnRelease(&Dcb->Resource);
        UdnRelease(&Vcb->Resource);
    }

    return Status;
}

/* ------------------------------------------------------------------ */
/* IRP_MN_NOTIFY_CHANGE_DIRECTORY                                      */
/* ------------------------------------------------------------------ */

#ifdef UDN_NT31

/*
 * NT 3.1 does not export the FsRtlNotifyFull API, so a directory-change
 * notify request cannot be handed to the FsRtl notify package. Completing it
 * at once makes the caller (File Manager) re-read the directory and re-arm
 * the notify in a tight loop. Instead the request is held pending on the
 * volume's list and completed when its handle is cleaned up or it is
 * cancelled. (No live notification; a manual refresh works.)
 */
static VOID NTAPI
UdnCancelNotifyIrp (
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp
    )
{
    UNREFERENCED_PARAMETER(DeviceObject);

    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    IoReleaseCancelSpinLock(Irp->CancelIrql);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

VOID
UdnNotifyCleanupList (
    PUDN_VCB Vcb,
    PUDN_CCB Ccb
    )
{
    KIRQL Irql;
    LIST_ENTRY Done;
    PLIST_ENTRY Entry, Next;
    PIRP Nirp;
    PIO_STACK_LOCATION Nsp;

    InitializeListHead(&Done);

    IoAcquireCancelSpinLock(&Irql);
    for (Entry = Vcb->DirNotifyList.Flink; Entry != &Vcb->DirNotifyList; Entry = Next) {
        Next = Entry->Flink;
        Nirp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Nsp = IoGetCurrentIrpStackLocation(Nirp);

        if (Ccb == NULL || Nsp->FileObject->FsContext2 == Ccb) {
            Nirp->CancelRoutine = NULL;
            RemoveEntryList(Entry);
            InsertTailList(&Done, Entry);
        }
    }
    IoReleaseCancelSpinLock(Irql);

    while (!IsListEmpty(&Done)) {
        Entry = RemoveHeadList(&Done);
        Nirp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Nirp->IoStatus.Status = STATUS_NOTIFY_CLEANUP;
        Nirp->IoStatus.Information = 0;
        IoCompleteRequest(Nirp, IO_NO_INCREMENT);
    }
}

#else

VOID
UdnNotifyCleanupList (
    PUDN_VCB Vcb,
    PUDN_CCB Ccb
    )
{
    FsRtlNotifyCleanup(Vcb->NotifySync, &Vcb->DirNotifyList, Ccb);
}

#endif /* UDN_NT31 */

static NTSTATUS
UdnNotifyChangeDirectory (
    PUDN_IRP_CONTEXT Ctx,
    PUDN_FCB Dcb,
    PUDN_CCB Ccb
    )
{
    PUDN_VCB Vcb = Dcb->Vcb;
    PIO_STACK_LOCATION IrpSp = Ctx->IrpSp;
    NTSTATUS Status;
#ifdef UDN_NT31
    KIRQL Irql;
    BOOLEAN Cancelled = FALSE;
#endif

    (VOID)ExAcquireResourceExclusiveLite(&Vcb->Resource, TRUE);

    __try {

        Status = UdnVerifyVcb(Ctx, Vcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

#ifdef UDN_NT31
        UNREFERENCED_PARAMETER(IrpSp);
        UNREFERENCED_PARAMETER(Ccb);

        IoMarkIrpPending(Ctx->Irp);
        IoAcquireCancelSpinLock(&Irql);
        if (Ctx->Irp->Cancel) {
            IoReleaseCancelSpinLock(Irql);
            Cancelled = TRUE;
        } else {
            InsertTailList(&Vcb->DirNotifyList, &Ctx->Irp->Tail.Overlay.ListEntry);
            Ctx->Irp->CancelRoutine = UdnCancelNotifyIrp;
            IoReleaseCancelSpinLock(Irql);
        }
        Ctx->Flags |= UDN_CTX_NO_COMPLETE;
        Status = STATUS_PENDING;
#else
        Status = UdnBuildFullName(Dcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        FsRtlNotifyFullChangeDirectory(Vcb->NotifySync,
                                       &Vcb->DirNotifyList,
                                       Ccb,
                                       (PSTRING)&Dcb->FullName,
                                       (BOOLEAN)((IrpSp->Flags & SL_WATCH_TREE) != 0),
                                       FALSE,
                                       UdnXSp(IrpSp)->Parameters.NotifyDirectory.CompletionFilter,
                                       Ctx->Irp,
                                       NULL,
                                       NULL);

        Ctx->Flags |= UDN_CTX_NO_COMPLETE;
        Status = STATUS_PENDING;
#endif

    } __finally {

        UdnRelease(&Vcb->Resource);
    }

#ifdef UDN_NT31
    if (Cancelled) {
        Ctx->Irp->IoStatus.Status = STATUS_CANCELLED;
        Ctx->Irp->IoStatus.Information = 0;
        IoCompleteRequest(Ctx->Irp, IO_NO_INCREMENT);
    }
#endif

    return Status;
}

VOID
UdnNotifyChange (
    PUDN_VCB Vcb,
    PUDN_FCB Fcb,
    ULONG Filter,
    ULONG Action
    )
{
#ifdef UDN_NT31
    UNREFERENCED_PARAMETER(Vcb);
    UNREFERENCED_PARAMETER(Fcb);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(Action);
#else
    if (Fcb->ParentDcb == NULL || !NT_SUCCESS(UdnBuildFullName(Fcb))) {
        return;
    }

    FsRtlNotifyFullReportChange(Vcb->NotifySync,
                                &Vcb->DirNotifyList,
                                (PSTRING)&Fcb->FullName,
                                (USHORT)(Fcb->FullName.Length - Fcb->Name.Length),
                                NULL,
                                NULL,
                                Filter,
                                Action,
                                NULL);
#endif
}

NTSTATUS
UdnCommonDirectoryControl (
    PUDN_IRP_CONTEXT Ctx
    )
{
    PFILE_OBJECT FileObject = Ctx->IrpSp->FileObject;
    PUDN_FCB Dcb = (PUDN_FCB)FileObject->FsContext;
    PUDN_CCB Ccb = (PUDN_CCB)FileObject->FsContext2;

    if (Dcb == NULL || Ccb == NULL || !UdnIsDcb(Dcb)) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Ctx->IrpSp->MinorFunction) {

    case IRP_MN_QUERY_DIRECTORY:
        return UdnQueryDirectory(Ctx, Dcb, Ccb);

    case IRP_MN_NOTIFY_CHANGE_DIRECTORY:
        return UdnNotifyChangeDirectory(Ctx, Dcb, Ccb);
    }

    return STATUS_INVALID_DEVICE_REQUEST;
}
