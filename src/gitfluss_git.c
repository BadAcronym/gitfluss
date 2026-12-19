#include "gitfluss.h"
#include "gf_print_macros.h"

#include "datasurf_main.h"

#include "pd_path.h"
#include "pd_util.h"

#include <inttypes.h>
#include <memory.h>

#define TEN_MILLION 10000000

s_global const StringView sep             = { .size = 1,  .data = "/"                 };
s_global const StringView spaceKarat      = { .size = 2,  .data = " <"                };
s_global const StringView karatSpace      = { .size = 2,  .data = "> "                };
s_global const StringView idxIdent        = { .size = 4,  .data = ".idx"              };
s_global const StringView refIdent        = { .size = 4,  .data = "ref:"              };
s_global const StringView nullView        = { .size = 4,  .data = "\0\0\0\0"          };
s_global const StringView PNAM            = { .size = 4,  .data = "PNAM"              };
s_global const StringView BTMP            = { .size = 4,  .data = "BTMP"              };
s_global const StringView OIDF            = { .size = 4,  .data = "OIDF"              };
s_global const StringView OIDL            = { .size = 4,  .data = "OIDL"              };
s_global const StringView CDAT            = { .size = 4,  .data = "CDAT"              };
s_global const StringView EDGE            = { .size = 4,  .data = "EDGE"              };
s_global const StringView BASE            = { .size = 4,  .data = "BASE"              };
s_global const StringView OOFF            = { .size = 4,  .data = "OOFF"              };
s_global const StringView LOFF            = { .size = 4,  .data = "LOFF"              };
s_global const StringView RIDX            = { .size = 4,  .data = "RIDX"              };
s_global const StringView idxV2Magic      = { .size = 4,  .data = "\377tOc"           };
s_global const StringView authorIdent     = { .size = 6,  .data = "author"            };
s_global const StringView parentIdent     = { .size = 6,  .data = "parent"            };
s_global const StringView sha256Ident     = { .size = 6,  .data = "sha256"            };
s_global const StringView committerIdent  = { .size = 9,  .data = "committer"         };
s_global const StringView objFormatIdent  = { .size = 14, .data = "objectFormat ="    };
s_global const StringView gitObjectFolder = { .size = 14, .data = "/.git/objects/"    };
s_global const StringView headPackedIdent = { .size = 15, .data = "refs/heads/main"   };
s_global const StringView packedHeadIdent = { .size = 17, .data = "/.git/packed-refs" };

s_global const char *magicMIDX = "MIDX";
s_global const char *magicCGPH = "CGPH";

s_global const char hexValues[] = "0123456789abcdef";

f_internal void gfValueToHexString
(
    const u08 *src,
    const u08 byteCount,
    char      *dst
){
    for(u08 i = 0; i < byteCount; ++i)
    {
        dst[2 * i]     = hexValues[src[i] >> 4];
        dst[2 * i + 1] = hexValues[src[i] & 0x0F];
    }
}

f_internal void gfHexStringToValue
(
    const char *src,
    const u08  byteCount,
    u08        *dst
){
    for(u08 i = 0; i < byteCount; ++i)
    {
        u08 loVal = (u08)src[i * 2 + 1];
        u08 hiVal = (u08)src[i * 2];

        u08 lo = loVal > '9' ? loVal - 'a' + 10 : loVal - 0x30;
        u08 hi = hiVal > '9' ? hiVal - 'a' + 10 : hiVal - 0x30;
        dst[i] = (u08)(lo | hi << 4);
    }
}

f_internal inline i64 readTimeFromStr
(
    String str
){
    i64 time = 0;

    for(u08 i = 0; i < str.size; ++i)
    {
        if(str.data[i] == 0x20 || str.data[i] == 0x0A || !str.data[i])
        {
            break;
        }
        time *= 10;
        time += str.data[i] - '0';
    }

    return time;
}

void gfFreeCommit
(
    gfCommitInfo *commit
){
    if(!commit)
    {
        return;
    }

    commit->authorTime    = 0;
    commit->committerTime = 0;

    pdBBFree(&commit->hash);
    pdSVFree(&commit->summary);

    if(commit->parentHashes)
    {
        for(u16 i = 0; i < pdStackSize(commit->parentHashes); ++i)
        {
            pdBBFree(&commit->parentHashes[i]);
        }
        pdStackFree(commit->parentHashes);
        commit->parentHashes = 0;
    }

    pdSVFree(&commit->authorName);
    pdSVFree(&commit->authorMail);
    pdSVFree(&commit->committerName);
    pdSVFree(&commit->committerMail);
}

f_internal bool readCommitFromPtr
(
    u08          *commitBuf,
    gfCommitInfo *commit,
    BinBuffer    hash,
    u64          bufsize
){
    GF_ASSERT(commitBuf, "passed nullptr buffer to readCommitFromPtr.");
    GF_ASSERT(commit,    "passed nullptr commit to readCommitFromPtr.");
    GF_ASSERT(hash.data, "passed nullptr hash data to readCommitFromPtr.");

    commit->hash = hash;

    char lineBuf[1024] = {0};

    String line;
    line.data = lineBuf;
    line.size = 1024;

    StringView commitBufSV = {0};
    commitBufSV.data = (char*)commitBuf;
    commitBufSV.size = bufsize;

    pdStackReserve(commit->parentHashes, 2);

    u64 index = 0;
    while(pdSVReadLine(commitBufSV, &index, &line, 1024))
    {
        if(pdSVFind(parentIdent, *((StringView*)&line)) == line.data)
        {
            line.data += parentIdent.size + 1;
            line.size -= parentIdent.size + 1;

            u08 *parentBuf = malloc(hash.size);

            BinBuffer numericalParent;
            numericalParent.data = parentBuf;
            numericalParent.size = hash.size;

            gfHexStringToValue(line.data, (u08)hash.size, parentBuf);

            pdStackPush(commit->parentHashes, numericalParent);
        }
        else if(pdSVFind(authorIdent, *((StringView*)&line)) == line.data)
        {
            const char *karatLoc = pdSVFind(spaceKarat, *((StringView*)&line));

            StringView authorName;
            authorName.data = line.data + authorIdent.size + 1;
            authorName.size = (u64)(karatLoc - authorName.data);

            line.data = line.data + authorName.size;
            line.size -= authorName.size + 2;

            const char *karatEndLoc = pdSVFind(karatSpace, *((StringView*)&line));

            StringView authorMail;
            authorMail.data = (char*)(authorName.data + authorName.size + 2);
            authorMail.size = (u64)(karatEndLoc - authorMail.data);

            line.data = (char*)authorMail.data + authorMail.size + 2;
            line.size -= authorMail.size + 2;

            commit->authorName = pdSVCpy(authorName);
            commit->authorMail = pdSVCpy(authorMail);
            commit->authorTime = readTimeFromStr(line);
        }
        else if(pdSVFind(committerIdent, *((StringView*)&line)) == line.data)
        {
            const char *karatLoc = pdSVFind(spaceKarat, *((StringView*)&line));

            StringView committerName;
            committerName.data = line.data + committerIdent.size + 1;
            committerName.size = (u64)(karatLoc - committerName.data);

            line.data = line.data + committerName.size;
            line.size -= committerName.size + 2;

            const char *karatEndLoc = pdSVFind(karatSpace, *((StringView*)&line));

            StringView committerMail;
            committerMail.data = (char*)(committerName.data + committerName.size + 2);
            committerMail.size = (u64)(karatEndLoc - committerMail.data);

            line.data = (char*)committerMail.data + committerMail.size + 2;
            line.size -= committerMail.size + 2;

            commit->committerName = pdSVCpy(committerName);
            commit->committerMail = pdSVCpy(committerMail);
            commit->committerTime = readTimeFromStr(line);
        }
    }

    if(pdSVReadLine(commitBufSV, &index, &line, 1024))
    {
        commit->summary = pdSVCpy(*((StringView*)&line));
    }

    // GF_TRACE("read commit:");
    // GF_TRACE("commit->hash:          '"PRI_SV"'", ARG_SV(commit->hash));
    // GF_TRACE("commit->summary:       '"PRI_SV"'", ARG_SV(commit->summary));
    //
    // #ifdef GF_PRI_TRACE
    // if(commit->parentHashes)
    // {
    //     for(u16 i = 0; i < pdArrSize(commit->parentHashes); ++i)
    //     {
    //         GF_TRACE("commit->parentHash:    '"PRI_SV"'", ARG_SV(commit->parentHashes[i]));
    //     }
    // }
    // #endif
    //
    // GF_TRACE("commit->authorName:    '"PRI_SV"'", ARG_SV(commit->authorName));
    // GF_TRACE("commit->authorMail:    '"PRI_SV"'", ARG_SV(commit->authorMail));
    // GF_TRACE("commit->committerName: '"PRI_SV"'", ARG_SV(commit->committerName));
    // GF_TRACE("commit->committerMail: '"PRI_SV"'", ARG_SV(commit->committerMail));
    // GF_TRACE("commit->authorTime:    %"PRIu64,    commit->authorTime);
    // GF_TRACE("commit->committerTime: %"PRIu64,    commit->committerTime);

    return true;
}

f_internal void readCommitFromFile
(
    StringView   path,
    BinBuffer    hash,
    gfCommitInfo *commit
){
    GF_TRACE("opening to read commit from path: '"PRI_SV"'", ARG_SV(path));

    char pathBuf[path.size + 1];
    pdSVCstr(path, pathBuf);

    BinBuffer commitFile = pdReadBinFile(pathBuf);
    if(!commitFile.data)
    {
        GF_WARN("failed to open commit file: '%s'", pathBuf);
        return;
    }

    GF_TRACE("reading commit from loose object.");

    u08         *dstBuf = malloc(GF_BUFSIZE * 4);
    DeflateInfo dfInfo  = dsReadZlibPtr(commitFile.data, commitFile.size,
                                        dstBuf, GF_BUFSIZE * 4, false);
    if(!dfInfo.success)
    {
        return;
    }

    readCommitFromPtr(dstBuf, commit, hash, GF_BUFSIZE * 4);
    free(dstBuf);
    free(commitFile.data);
}

bool readCommitFromDisk
(
    gfRepository *repo,
    BinBuffer    hash,
    gfCommitInfo *commit
){
    char textualBuf[repo->oidSize * 2];
    gfValueToHexString(hash.data, repo->oidSize, textualBuf);

    StringView hashStart;
    hashStart.data = textualBuf;
    hashStart.size = 2;

    StringView hashRest;
    hashRest.data = textualBuf + 2;
    hashRest.size = repo->oidSize * 2 - 2;

    char pathBuf[GF_MAX_PATH];
    StringView commitPath = pdSVConcat(repo->path, gitObjectFolder, pathBuf);
    commitPath = pdSVConcat(commitPath, hashStart, pathBuf);
    commitPath = pdSVConcat(commitPath, sep, pathBuf);
    commitPath = pdSVConcat(commitPath, hashRest, pathBuf);

    u08 result = pdVerifyPath(commitPath);
    if(result != PD_TYPE_FILE)
    {
        return false;
    }

    GF_TRACE("opening to read file: '"PRI_SV"'", ARG_SV(commitPath));
    readCommitFromFile(commitPath, hash, commit);
    return true;
}

f_internal bool readObjectHeader
(
    u08        *packFile,
    u64        *index,
    u64        packFileSize,
    gfPackInfo *outInfo
){
    u08 byte  = packFile[(*index)++];
    u64 chunk = 0;
    u08 shift = 4;
    outInfo->size = byte & 0x0F;
    outInfo->type = byte >> 4 & 0x07;

    GF_TRACE("identified type: %"PRIu8, outInfo->type);

    while(byte & 0x80)
    {
        if(*index >= packFileSize)
        {
            GF_ERROR("readObjectHeader index out of bounds. index: %"PRIu64", "
                     "fileSize: %"PRIu64, *index, packFileSize);
            return false;
        }

        byte  = packFile[(*index)++];
        chunk = byte & 0x7F;

        GF_ASSERT(shift < 64, "cannot shift more than 64 bits.");
        GF_ASSERT(chunk < (U64MAX >> shift), "chunk is too large.");

        outInfo->size |= chunk << shift;
        shift         += 7;
    }
    GF_ASSERT(outInfo->type > 0 && outInfo->type < 8, "invalid object type on obj: %"
              PRIu32". read Byte: 0x%X", outInfo->type, byte);

    return true;
}

f_internal bool resolveObjOnDisk
(
    gfRecurseInfo *info
){
    char hashBuf[info->repo->oidSize * 2];

    gfValueToHexString(info->hash.data, (u08)info->hash.size, hashBuf);

    StringView hashStart;
    hashStart.data = hashBuf;
    hashStart.size = 2;

    StringView hashRest;
    hashRest.data = hashBuf + 2;
    hashRest.size = info->repo->oidSize * 2 - 2;

    char pathBuf[GF_MAX_PATH];

    StringView objPath = pdSVConcat(info->repo->path, gitObjectFolder, pathBuf);
    objPath = pdSVConcat(objPath, hashStart, pathBuf);
    objPath = pdSVConcat(objPath, sep, pathBuf);
    objPath = pdSVConcat(objPath, hashRest, pathBuf);

    u08 result = pdVerifyPath(objPath);
    if(result != PD_TYPE_FILE)
    {
        return false;
    }
    GF_TRACE("opening to read object from path: '"PRI_SV"'", ARG_SV(objPath));

    BinBuffer zlibBuf = pdReadBinFile(pathBuf);
    if(!zlibBuf.data)
    {
        GF_ERROR("object '%s' does not exist on disk.", pathBuf);
        return false;
    }

    u08 *data = malloc(GF_BUFSIZE * 4);
    DeflateInfo defInfo = dsReadZlibPtr(zlibBuf.data, zlibBuf.size, data,
                                        GF_BUFSIZE * 4, false);

    free(zlibBuf.data);

    if(data[0] == 'c')
    {
        info->outInfo->type = GF_OBJ_COMMIT;
    }
    else if(data[0] == 't' && data[1] == 'r')
    {
        info->outInfo->type = GF_OBJ_TREE;
    }
    else if(data[0] == 'b')
    {
        info->outInfo->type = GF_OBJ_BLOB;
    }
    else if(data[0] == 't')
    {
        info->outInfo->type = GF_OBJ_TAG;
    }
    else
    {
        info->outInfo->type = GF_OBJ_RESERVED;
    }

    u64 index = 4;
    for(; index < defInfo.bytesWritten; ++index)
    {
        if(data[index] == '\0')
        {
            break;
        }
    }

    memmove(data, data + index, defInfo.bytesWritten - index);

    info->outInfo->size = defInfo.bytesWritten - index;
    info->outInfo->data = data;

    return true;
}

// f_internal inline bool readIDXFanout
// (
//     u08 *idxFile,
//     u64 *index,
//     u32 *fanouts
// ){
//     for(u16 i = 0; i < 256; ++i)
//     {
//         for(u08 j = 0; j < 4; ++j)
//         {
//             fanouts[i] |= (u32)(idxFile[(*index)++] << (8 * (3 - j)));
//         }
//     }
//
//     return true;
// }

// f_internal gfObjectOffset *readIDXV1
// (
//     u08 *idxFile,
//     u64 *index,
//     u08 oidSize,
//     u64 packFileSize
// ){
//     u32 fanout[256] = {0};
//     pdArr(gfObjectOffset) objof = 0;
//
//     //
//     GF_WARN("TODO: .idx V1 files unhandled.");
//     // -Wunused
//     printf("-Wunused: hash size: %u\n", oidSize * 2);
//     return 0;
//     //
//
//     if(!readIDXFanout(idxFile, index, fanout))
//     {
//         GF_ERROR("could not read fanouts of v1 IDX file.");
//         return 0;
//     }
//
//     for(u32 i = 0; i < fanout[255]; ++i)
//     {
//         u32 offset = 0;
//         for(u08 j = 0; j < 4; ++j)
//         {
//             offset |= (u32)(idxFile[(*index)++] << (8 * (3 - j)));
//         }
//
//         if(offset >= packFileSize)
//         {
//             GF_ERROR("pack offset is out of bounds.");
//             return 0;
//         }
//     }
//
//     return objof;
// }

// f_internal gfObjectOffset *readIDXV2
// (
//     u08 *idxFile,
//     u64 *index,
//     u08 oidSize,
//     u64 packFileSize
// ){
//     pdArr(gfObjectOffset) objof = 0;
//
//     u32 version = 0;
//     for(u08 j = 0; j < 4; ++j)
//     {
//         version |= (u32)idxFile[(*index)++] << (3 - j) * 8;
//     }
//
//     if(version != 2)
//     {
//         GF_ERROR("unknown IDX v2 version number: %"PRIu32, version);
//         return objof;
//     }
//
//     u32 fanout[256] = {0};
//     if(!readIDXFanout(idxFile, index, fanout))
//     {
//         GF_ERROR("could not read fanouts of v2 IDX file.");
//         return objof;
//     }
//
//     pdArrReserve(objof, fanout[255]);
//
//     for(u32 i = 0; i < fanout[255]; ++i)
//     {
//         char nameBuf[oidSize * 2];
//         gfValueToHexString(&idxFile[*index], oidSize, nameBuf);
//         *index += oidSize;
//
//         StringView name;
//         name.data = nameBuf;
//         name.size = oidSize * 2;
//
//         gfObjectOffset oo;
//         oo.hash = pdSVCpy(name);
//         pdArrPush(objof, oo);
//         // GF_TRACE("pushed object with hash '"PRI_SV"' to object-offset table.",
//         //          ARG_SV(oo.hash));
//     }
//
//     *index += fanout[255] * 4;
//
//     for(u32 i = 0; i < fanout[255]; ++i)
//     {
//         u32 offset = 0;
//         for(u08 j = 0; j < 4; ++j)
//         {
//             offset |= (u32)idxFile[(*index)++] << (3 - j) * 8;
//         }
//
//         if(offset & 0x80000000)
//         {
//             offset &= 0x7FFFFFFF;
//             // TODO: do something with these
//             GF_WARN("object offset via index into large offset table unhandled: %"
//                     PRIu32, offset);
//             continue;
//         }
//
//         if(offset >= packFileSize)
//         {
//             GF_ERROR("invalid pack offset %"PRIu32" for filesize %"PRIu64,
//                      offset, packFileSize);
//             pdArrFree(objof);
//             return objof;
//         }
//
//         objof[i].offset = offset;
//     }
//
//     return objof;
// }

f_internal u64 readDeltaSize
(
    u08 *buf,
    u64 *cursor,
    u64 bufsize
){
    u08 byte  = buf[(*cursor)++];
    u64 size  = byte & 0x7F;
    u64 chunk = 0;
    u08 shift = 7;

    while(byte & 0x80)
    {
        if(*cursor >= bufsize)
        {
            GF_ERROR("cursor out of bounds from readDeltaSize.");
            return 0;
        }

        byte  = buf[(*cursor)++];
        chunk = byte & 0x7F;

        GF_ASSERT(shift < 64, "cannot shift more than 64 bits.");
        GF_ASSERT(chunk < (U64MAX >> shift), "chunk is too large.");

        size  |= chunk << shift;
        shift += 7;
    }

    GF_TRACE("read delta size of %"PRIu64" from cursor %"PRIu64, size, *cursor);

    return size;
}

f_internal u08 *readDelta
(
    u08        *packFile,
    u64        *index,
    u64        deltaDataSize,
    gfPackInfo *outInfo
){
    GF_TRACE("reading delta...");

    if(!outInfo->data)
    {
        GF_ERROR("outInfo->data is nil. cannot actually read delta object.");
        return false;
    }

    u08 *deltaDataBuf = malloc(deltaDataSize);
    if(!deltaDataBuf)
    {
        GF_ERROR("failed to allocate buffer for delta data, size %"PRIu64,
                 deltaDataSize);
        return 0;
    }

    DeflateInfo info = dsReadZlibPtr(&packFile[*index], outInfo->size, deltaDataBuf,
                                     deltaDataSize, false);
    if(!info.success)
    {
        GF_ERROR("failed to read Zlib compressed data from packFile at index %"PRIu64
                 ". Read %"PRIu64" compressed bytes and wrote %"PRIu64" bytes.",
                 *index, info.bytesRead, info.bytesWritten);
        free(deltaDataBuf);
        return 0;
    }

    return deltaDataBuf;
}

f_internal bool applyDelta
(
    u64        deltaDataSize,
    u08        *deltaDataBuf,
    gfPackInfo *outInfo,
    u64        *cursorPos,
    u64        baseSize,
    u64        resultSize
){
    GF_TRACE("applying delta...");

    u64 cursor = *cursorPos;

    #ifdef TRACE
    printf("full bytes:\n");
    for(u64 i = 0; i < deltaDataSize; ++i)
    {
        printf("0x%"PRIx8" ", deltaDataBuf[i]);
    }
    printf("\n");
    #endif

    u08 *resultObjBuf = malloc(resultSize);
    if(!resultObjBuf)
    {
        GF_ERROR("failed to allocate buffer for result object, size %"PRIu64,
                 resultSize);
        goto error;
    }

    if(baseSize != outInfo->size)
    {
        GF_ERROR("baseSize %"PRIu64" does not match base object size %"PRIu64
                 " read from base object.", baseSize, outInfo->size);
        GF_TRACE("failed to apply delta.");
        free(resultObjBuf);
        goto error;
    }

    u64 resultIndex = 0;
    while(cursor < deltaDataSize)
    {
        u08 opcode = deltaDataBuf[cursor++];

        if(opcode & 0x80)
        {
            u64 copySize   = 0;
            u64 copyOffset = 0;

            for(u08 bit = 0; bit < 4; ++bit)
            {
                if(opcode & (1u << bit))
                {
                    if(cursor >= deltaDataSize)
                    {
                        GF_ERROR("(copyOffset parsing) cursor %"PRIu64" >= "
                                 "deltaDataSize %"PRIu64, cursor, deltaDataSize);
                        free(resultObjBuf);
                        goto error;
                    }

                    copyOffset |= (u64)deltaDataBuf[cursor++] << (bit * 8);
                }
            }

            for(u08 bit = 0; bit < 3; ++bit)
            {
                if(opcode & (1u << (bit + 4)))
                {
                    if(cursor >= deltaDataSize)
                    {
                        GF_ERROR("(copySize parsing) cursor %"PRIu64" >= deltaDataSize "
                                 "%"PRIu64, cursor, deltaDataSize);
                        free(resultObjBuf);
                        goto error;
                    }

                    copySize |= (u64)deltaDataBuf[cursor++] << (bit * 8);
                }
            }

            if(copySize == 0)
            {
                copySize = 0x10000;
            }

            if(copyOffset > baseSize || copySize > baseSize - copyOffset)
            {
                GF_ERROR("delta copy outside base object. offset: %"PRIu64", size: %"
                         PRIu64", baseSize: %"PRIu64, copyOffset, copySize, baseSize);
                free(resultObjBuf);
                goto error;
            }

            if(resultIndex > resultSize || copySize > resultSize - resultIndex)
            {
                GF_ERROR("delta copy outside result object: resultIndex: %"PRIu64
                         ", size: %"PRIu64", resultSize: %"PRIu64,
                         resultIndex, copySize, resultSize);
                free(resultObjBuf);
                goto error;
            }

            memcpy(resultObjBuf + resultIndex, outInfo->data + copyOffset, copySize);
            resultIndex += copySize;
        }
        else if(!opcode)
        {
            GF_ERROR("git delta instruction 0 is reserved.");
            free(resultObjBuf);
            goto error;
        }
        else
        {
            u08 size = opcode & 0x7F;

            if(resultIndex > resultSize || size > resultSize - resultIndex)
            {
                GF_ERROR("delta write outside result object: resultIndex: %"PRIu64
                         ", size: %"PRIu32", resultSize: %"PRIu64,
                         resultIndex, size, resultSize);
                free(resultObjBuf);
                goto error;
            }

            memcpy(resultObjBuf + resultIndex, deltaDataBuf + cursor, size);
            resultIndex += size;
            cursor      += size;
        }
    }

    GF_ASSERT(resultIndex == resultSize, "resultIndex %"PRIu64" does not match "
              "resultSize %"PRIu64".", resultIndex, resultSize);

    free(deltaDataBuf);
    outInfo->data = resultObjBuf;
    outInfo->size = resultSize;
    return true;

error:
    free(deltaDataBuf);
    return false;
}

f_internal bool readAndApplyDelta
(
    u08        *packFile,
    u64        *index,
    u64        deltaDataSize,
    gfPackInfo *outInfo
){
    u08 *deltaDataBuf = readDelta(packFile, index, deltaDataSize, outInfo);

    u64 cursor = 0;
    u64 base   = readDeltaSize(deltaDataBuf, &cursor, deltaDataSize);
    u64 result = readDeltaSize(deltaDataBuf, &cursor, deltaDataSize);

    return applyDelta(deltaDataSize, deltaDataBuf, outInfo, &cursor, base, result);
}

f_internal void readMIDXFile
(
    gfRepository *repo,
    BinBuffer    midxFile
){
    u64 index = 0;
    for(; index < 4; ++index)
    {
        if(midxFile.data[index] != magicMIDX[index])
        {
            GF_ERROR("MIDX header mismatch.");
            return;
        }
    }

    ++index;
    // u08 version = midxFile.data[index++];
    u08 objID   = midxFile.data[index++];

    if(objID == 1 && repo->oidSize != 20)
    {
        GF_ERROR("objID mismatch (SHA-1) with hash length (%"PRIu8")", repo->oidSize);
        return;
    }
    else if(objID == 2 && repo->oidSize != 32)
    {
        GF_ERROR("objID mismatch (SHA-256) with hash length (%"PRIu8")", repo->oidSize);
        return;
    }

    u08 numChunks = midxFile.data[index++];
    u08 midxCount = midxFile.data[index++];

    GF_ASSERT(midxCount == 0, "expected 0.");

    u32 numPackfiles = 0;
    for(u08 i = 0; i < 4; ++i)
    {
        numPackfiles |= (u32)(midxFile.data[index++] << (8 * (3 - i)));
    }
    GF_TRACE("found %"PRIu32" packfiles.", numPackfiles);

    for(u08 i = 0; i < numChunks + 1; ++i)
    {
        StringView chunkName;
        chunkName.data = (const char *)(midxFile.data + index);
        chunkName.size = 4;

        if(pdSVSame(nullView, chunkName))
        {
            GF_TRACE("exit chunk loop.");
            break;
        }

        index += 4;

        u64 offset = 0;
        for(u08 j = 0; j < 8; ++j)
        {
            offset |= (u64)(midxFile.data[index++]) << (8 * (7 - j));
        }

        GF_TRACE("chunk name: "PRI_SV, ARG_SV(chunkName));
        GF_TRACE("chunk offset: %"PRIu64, offset);

        if(pdSVSame(chunkName, PNAM))
        {
            while(true)
            {
                StringView filename = pdCstrSV((const char *)midxFile.data + offset);
                if(!filename.size)
                {
                    break;
                }

                pdArrPush(repo->idxFileNames, filename);
                GF_TRACE("found idx: '"PRI_SV"'", ARG_SV(filename));
                offset += filename.size + 1;
            }

            pdArrReserve(repo->packFiles, numPackfiles);

            char dirBuf[GF_MAX_PATH];
            pdSVCstr(repo->path, dirBuf);

            StringView directory;
            directory.data = dirBuf;
            directory.size = repo->path.size;

            for(size j = 0; j < pdArrSize(repo->idxFileNames); ++j)
            {
                char packBuf[GF_MAX_PATH];
                StringView tmp = pdSVConcat(repo->path, gitObjectFolder, packBuf);

                packBuf[tmp.size]     = '/';
                packBuf[tmp.size + 1] = 'p';
                packBuf[tmp.size + 2] = 'a';
                packBuf[tmp.size + 3] = 'c';
                packBuf[tmp.size + 4] = 'k';
                packBuf[tmp.size + 5] = '/';

                tmp.size += 6;

                tmp = pdSVConcat(tmp, repo->idxFileNames[j], packBuf);

                packBuf[tmp.size - 3] = 'p';
                packBuf[tmp.size - 2] = 'a';
                packBuf[tmp.size - 1] = 'c';
                packBuf[tmp.size]     = 'k';

                BinBuffer packFile = pdReadBinFile(packBuf);
                pdArrPush(repo->packFiles, packFile);
            }
        }
        else if(pdSVSame(chunkName, OIDF))
        {
            repo->midxOIDF = offset;
        }
        else if(pdSVSame(chunkName, OIDL))
        {
            repo->midxOIDL = offset;
        }
        else if(pdSVSame(chunkName, OOFF))
        {
            repo->midxOOFF = offset;
        }
        else if(pdSVSame(chunkName, LOFF))
        {
            repo->midxLOFF = offset;
        }
        else if(pdSVSame(chunkName, BTMP))
        {
            GF_TRACE("BTMP skipped.");
        }
        else if(pdSVSame(chunkName, RIDX))
        {
            GF_TRACE("RIDX skipped.");
        }
    }

    repo->midxFile = midxFile;
}

f_internal void readMIDXDir
(
    void
){
    // TODO: look in MIDX.d -> MIDX-chain -> MIDX -> PACK + OFS, read, cache.

    //
    GF_WARN("multi-pack-index.d unhandled.");
    //
}

f_internal void readMIDX
(
    gfRepository *repo
){
    if(repo && repo->midxFile.data)
    {
        return;
    }

    char pathBuf[GF_MAX_PATH];
    StringView add   = pdCstrSV("/.git/objects/pack/multi-pack-index");
    StringView midx  = pdSVConcat(repo->path, add, pathBuf);
    StringView midxD = pdSVConcat(midx, pdCstrSV(".d/"), pathBuf);

    if(pdVerifyPath(midx) == PD_TYPE_FILE)
    {
        GF_TRACE("found multi-pack-index file under '"PRI_SV"'", ARG_SV(midx));

        pathBuf[midx.size] = '\0';
        BinBuffer midxFile = pdReadBinFile(midx.data);
        if(!midxFile.data)
        {
            GF_ERROR("couldn't read multi-pack-index file.");
            return;
        }

        readMIDXFile(repo, midxFile);
    }
    else if(pdVerifyPath(midxD) == PD_TYPE_DIRECTORY)
    {
        readMIDXDir();
    }

    GF_TRACE("read MIDX.");
}

// f_internal bool findObjectOffset
// (
//     gfRepository *repo,
//     StringView   hash,
//     u64          *offset,
//     BinBuffer    *packFile
// ){
//     char packBuf[GF_MAX_PATH];
//
//     StringView pack;
//     pack.data = "/.git/objects/pack/";
//     pack.size = 19;
//
//     pack = pdSVConcat(repo->path, pack, packBuf);
//
//     char       listBuf[GF_MAX_PATH * 2];
//     StringView list      = pdListFiles(pack, listBuf);
//     u64        fileCount = pdSVCountByDelim(list, ';');
//
//     StringView fileBuf[fileCount];
//     for(u64 i = 0; i < fileCount; ++i)
//     {
//         fileBuf[i].data = 0;
//         fileBuf[i].size = 0;
//     }
//
//     pdSVSeparateByDelim(list, fileBuf, ';', fileCount);
//
//     for(u64 f = 0; f < fileCount; ++f)
//     {
//         if(pdSVFind(idxIdent, fileBuf[f]))
//         {
//             u64 finalOff = 0;
//
//             char tmpBuf[GF_MAX_PATH];
//             StringView idxPath = pdSVConcat(pack, fileBuf[f], tmpBuf);
//
//             BinBuffer idxFileBuf = pdReadBinFile(tmpBuf);
//             if(!idxFileBuf.data)
//             {
//                 GF_ERROR("failed to open idxFile from findObjectOffset.");
//                 return false;
//             }
//
//             bool v2 = true;
//             for(u08 i = 0; i < 4; ++i)
//             {
//                 if((char)idxFileBuf.data[i] != idxV2Magic.data[i])
//                 {
//                     v2 = false;
//                 }
//             }
//
//             u64 index      = 4;
//             u32 foundIndex = U32MAX;
//
//             if(v2)
//             {
//                 u32 version = 0;
//                 for(u08 i = 0; i < 4; ++i)
//                 {
//                     version |= (u32)idxFileBuf.data[index++] << ((3 - i) * 8);
//                 }
//
//                 if(version != 2)
//                 {
//                     GF_ERROR("unknown IDX v2 version number: %"PRIu32, version);
//                     return false;
//                 }
//
//                 u32 fanout[256] = {0};
//                 if(!readIDXFanout(idxFileBuf.data, &index, fanout))
//                 {
//                     GF_ERROR("could not read fanouts of v2 IDX file.");
//                     return false;
//                 }
//
//                 for(u32 i = 0; i < fanout[255]; ++i)
//                 {
//                     char nameBuf[hash.size];
//                     gfValueToHexString(&idxFileBuf.data[index], (u08)(hash.size / 2),
//                                  nameBuf);
//                     index += (u08)hash.size / 2;
//
//                     StringView name = {0};
//                     name.data = nameBuf;
//                     name.size = hash.size;
//
//                     if(pdSVSame(hash, name))
//                     {
//                         GF_TRACE("FOUND OBJECT '"PRI_SV"' IN FILE '"PRI_SV
//                                  "' AT INDEX %"PRIu32,
//                                  ARG_SV(hash), ARG_SV(idxPath), i);
//                         foundIndex = i;
//                         break;
//                     }
//                 }
//
//                 if(foundIndex == U32MAX)
//                 {
//                     free(idxFileBuf.data);
//                     continue;
//                 }
//
//                 u64 offsetTablePos = 8 + 256 * 4 + fanout[255] * hash.size / 2 +
//                                      fanout[255] * 4;
//                 u64 entryPos = offsetTablePos + (u64)foundIndex * 4;
//
//                 index = entryPos;
//
//                 for(u08 j = 0; j < 4; ++j)
//                 {
//                     finalOff |= (u32)(idxFileBuf.data[index++] << (8 * (3 - j)));
//                 }
//
//                 if(finalOff & 0x80000000)
//                 {
//                     finalOff &= 0x7FFFFFFF;
//                     // TODO: do something with these
//                     GF_WARN("object offset via index into large offset table unhandled:"
//                             " %" PRIu64, finalOff);
//                     return false;
//                 }
//
//                 char packFileBuf[idxPath.size + 2];
//                 packFileBuf[idxPath.size + 1] = '\0';
//
//                 pdSVTrim(&idxPath, 3, SV_RIGHT);
//                 pdSVConcat(idxPath, pdCstrSV("pack"), packFileBuf);
//
//                 *offset   = finalOff;
//                 *packFile = pdReadBinFile(packFileBuf);
//                 if(!packFile)
//                 {
//                     GF_ERROR("failed to read packFile in findObjectOffset.");
//                     return false;
//                 }
//                 return true;
//             }
//             else
//             {
//                 //
//                 GF_ERROR("IDX v1 from findObjectOffset unhandled.");
//                 //
//             }
//
//             free(idxFileBuf.data);
//         }
//     }
//
//     return false;
// }

bool findObjectInMIDX
(
    gfRepository *repo,
    BinBuffer    hash,
    u32          *packFileID,
    u64          *offset
){
    if(!repo)
    {
        GF_ERROR("null repo.");
        return false;
    }

    if(!repo->midxFile.data)
    {
        return false;
    }

    u08 *oidfData = repo->midxFile.data + repo->midxOIDF;
    u08 *oidlData = repo->midxFile.data + repo->midxOIDL;
    u08 *ooffData = repo->midxFile.data + repo->midxOOFF;

    u08 *numericalHash = hash.data;

    u32 bucket = numericalHash[0];

    u32 lo = 0;
    u32 hi = 0;

    if(bucket)
    {
        u08 *start = oidfData + (bucket - 1) * 4;
        for(u08 i = 0; i < 4; ++i)
        {
            lo |= (u32)start[i] << (8 * (3 - i));
        }
    }

    u08 *start = oidfData + bucket * 4;
    for(u08 i = 0; i < 4; ++i)
    {
        hi |= (u32)start[i] << (8 * (3 - i));
    }

    u32 left  = lo;
    u32 right = hi;

    while(left < right)
    {
        u32 mid = left + (right - left) / 2;
        u08 *maybe = oidlData + (u64)mid * repo->oidSize;

        if(memcmp(maybe, numericalHash, repo->oidSize) < 0)
        {
            left = mid + 1;
        }
        else
        {
            right = mid;
        }
    }

    if(left >= hi ||
       memcmp(oidlData + (u64)left * repo->oidSize, numericalHash, repo->oidSize)
    ){
        return false;
    }

    u08 *entry = ooffData + (u64)left * 8;

    u32 objPackID = 0;
    u32 objOffset = 0;

    for(u08 i = 0; i < 4; ++i)
    {
        objPackID |= (u32)entry[i] << (8 * (3 - i));
        objOffset |= (u32)entry[4 + i] << (8 * (3 - i));
    }

    u64 finalOffset = objOffset;

    if(objOffset & 0x80000000)
    {
        if(!repo->midxLOFF)
        {
            GF_ERROR("MIDX entry uses a large offset but has no LOFF chunk.");
            return false;
        }

        u32 loffIndex = objOffset & 0x7fffffff;
        u64 loffOffset = repo->midxLOFF + (u64)loffIndex * 8;

        if(loffOffset + 8 > repo->midxFile.size)
        {
            GF_ERROR("MIDX LOFF entry is out of bounds.");
            return false;
        }

        finalOffset = 0;
        for(u08 i = 0; i < 8; ++i)
        {
            finalOffset |= (u64)repo->midxFile.data[loffOffset + i] << (8 * (7 - i));
        }
    }

    *packFileID = objPackID;
    *offset     = finalOffset;

    return true;
}

f_internal bool resolveObjRecurse
(
    gfRecurseInfo *info
){
    u64                entryStart = *info->index;
    pdArr(gfPackInfo*) cache      = info->cache;
    u08                *packFile  = info->repo->packFiles[info->packFileID].data;
    u64                *index     = info->index;
    u08                oidSize    = info->repo->oidSize;
    u64                fileSize   = info->repo->packFiles[info->packFileID].size;
    gfPackInfo         *outInfo   = info->outInfo;

    outInfo->offset = entryStart;

    u08        lastTwo = entryStart & 0xFF;
    gfPackInfo *arr    = cache ? cache[lastTwo] : 0;
    if(arr)
    {
        u64 arrSize = pdArrSize(arr);
        GF_TRACE("LOOKING FOR CACHED OBJECT FOR OFFSET: %"PRIu64, outInfo->offset);
        for(u16 i = 0; i < arrSize; ++i)
        {
            if(arr[i].offset == entryStart)
            {
                GF_TRACE("FOUND CACHED OBJECT FOR OFFSET: %"PRIu64, outInfo->offset);
                outInfo->data = arr[i].data;
                outInfo->size = arr[i].size;
                outInfo->type = arr[i].type;
                return true;
            }
        }
    }
    else
    {
        GF_TRACE("no objects in cache[0x%"PRIx8"]. skipping...", lastTwo);
    }

    if(*index == U64MAX)
    {
        GF_TRACE("resolving by name and not by offset.");

        u32 packFileID = 0;
        u64 offset     = 0;

        // FIXME: implement this
        // if(findObjectInMIDX(info->repo, info->hash, &packFileID, &offset))
        // {
        //     u08        *savedPackFile = info->repo->packFiles[info->packFileID].data;
        //     u64        savedFileSize  = info->repo->packFiles[info->packFileID].size;
        //     u64        *savedIndex    = info->index;
        //     BinBuffer  savedHash      = info->hash;
        //
        //     return false;
        //
        //     info->packFile = readPack.data;
        //     info->fileSize = readPack.size;
        //     info->index    = &offset;
        //
        //     bool success = resolveObjRecurse(info);
        //
        //     info->packFile = savedPackFile;
        //     info->fileSize = savedFileSize;
        //     info->index    = savedIndex;
        //     info->hash     = savedHash;
        // }

        return resolveObjOnDisk(info);
    }

    GF_TRACE("resolving by offset...");

    if(!readObjectHeader(packFile, index, fileSize, outInfo))
    {
        GF_ERROR("failed to read object header from index %"PRIu64, *index);
        return false;
    }

    GF_ASSERT(outInfo->type != 0, "object of type 0 is invalid.");
    GF_ASSERT(outInfo->type != GF_OBJ_RESERVED, "object of type 5 is reserved.");
    GF_ASSERT(outInfo->type <= GF_OBJ_REF_DELTA, "object of type %"PRIu8" is greater "
              "than the maxiumum of 7.", outInfo->type);

    if(outInfo->type == GF_OBJ_TREE ||
       outInfo->type == GF_OBJ_BLOB ||
       outInfo->type == GF_OBJ_TAG
    ){
        GF_TRACE("skipping base object of type %"PRIu8, outInfo->type);
        return true;
    }
    else if(outInfo->type == GF_OBJ_COMMIT)
    {
        GF_TRACE("identified commit object.");

        u08 *buf = calloc(outInfo->size, 1);
        if(!buf)
        {
            GF_ERROR("failed to allocate new outInfo->data of size %"PRIu64,
                     outInfo->size);
            return false;
        }

        GF_TRACE("reading commit from offset %"PRIu64" in packfile. Bufsize: %"PRIu64,
                 *index, outInfo->size);

        DeflateInfo dfInfo = dsReadZlibPtr(&packFile[*index], 1024, buf, outInfo->size,
                                           false);

        if(!dfInfo.success)
        {
            GF_ERROR("could not successfully read base object from offset %"PRIu64,
                     *index);
            free(buf);
            return false;
        }

        GF_ASSERT(dfInfo.bytesWritten == outInfo->size, "expected to decompress into %"
                  PRIu64" bytes, actual: %"PRIu64".",
                  outInfo->size, dfInfo.bytesWritten);

        outInfo->data   = buf;
        outInfo->offset = entryStart;
        GF_TRACE("CACHING OBJECT (COMMIT) FOR OFFSET: %"PRIu64, outInfo->offset);
        pdArrPush(cache[lastTwo], *outInfo);
        return true;
    }
    else if(outInfo->type == GF_OBJ_OFS_DELTA)
    {
        GF_TRACE("identified ofs delta object.");

        u08 byte   = packFile[(*index)++];
        u64 offset = byte & 0x7F;

        while(byte & 0x80)
        {
            if(*index >= fileSize)
            {
                GF_ERROR("index out of bounds from OBJ_OFS_DELTA.");
                return false;
            }
            byte   = packFile[(*index)++];
            offset = ((offset + 1) << 7) | (byte & 0x7F);
        }

        if(offset >= entryStart)
        {
            GF_ERROR("negative offset %"PRIu64" is larger than current position of "
                     "file %"PRIu64".", offset, entryStart);
            return false;
        }

        GF_TRACE("read OFS_DELTA object with offset -%"PRIu64, offset);

        u64 indexRec = (entryStart - offset);
        GF_TRACE("jumping from packFile entryStart %"PRIu64" back to index %"PRIu64
                 "...", entryStart, indexRec);

        u64 deltaSize = outInfo->size;
        info->firstCall = false;
        info->index     = &indexRec;

        if(!resolveObjRecurse(info))
        {
            GF_ERROR("could not read recursive object from OBJ_OFS_DELTA.");
            return false;
        }

        if(info->outInfo->type != GF_OBJ_COMMIT)
        {
            GF_TRACE("skipping non-commit base object.");
            return true;
        }

        if(!readAndApplyDelta(packFile, index, deltaSize, outInfo))
        {
            GF_ERROR("could not apply delta from OBJ_OFS_DELTA.");
            return false;
        }

        outInfo->offset = entryStart;
        GF_TRACE("CACHING OBJECT (OFS_DELTA) FOR OFFSET: %"PRIu64, outInfo->offset);
        pdArrPush(cache[lastTwo], *outInfo);
        return true;
    }
    else if(outInfo->type == GF_OBJ_REF_DELTA)
    {
        GF_TRACE("identified ref delta object.");

        BinBuffer name;
        name.data = &packFile[*index];
        name.size = oidSize;

        u64 deltaSize = outInfo->size;

        GF_TRACE("read REF_DELTA object of size: %"PRIu64, outInfo->size);

        u64 noIndex = U64MAX;
        info->firstCall = false;
        info->index     = &noIndex;
        info->hash      = name;

        if(!resolveObjRecurse(info))
        {
            GF_ERROR("could not read recursive object from OBJ_REF_DELTA.");
            return false;
        }

        if(info->outInfo->type != GF_OBJ_COMMIT)
        {
            GF_TRACE("skipping non-commit base object.");
            return true;
        }

        if(!readAndApplyDelta(packFile, index, deltaSize, outInfo))
        {
            GF_ERROR("could not apply delta from OBJ_OFS_DELTA.");
            return false;
        }

        outInfo->offset = entryStart;
        GF_TRACE("CACHING OBJECT (REF_DELTA) FOR OFFSET: U64MAX");
        pdArrPush(cache[U64MAX & 0xFF], *outInfo);
        return true;
    }

    return false;
}

// NOTE: I shouldn't need this anymore? I might.
// f_internal bool readCommitsFromOffsets
// (
//     gfRepository          *repo,
//     BinBuffer             packFile,
//     pdArr(gfObjectOffset) objof,
//     size                  arraySize,
//     pdArr(gfPackInfo*)    cache
// ){
//     gfRecurseInfo info = {0};
//     info.packFile = packFile.data;
//     info.fileSize = packFile.size;
//     info.cache    = cache;
//     info.repo     = repo;
//
//     GF_ASSERT(arraySize < U32MAX, "arraySize >= U32MAX!");
//     GF_TRACE("reading %"PRIu64" objects from offsets into packfile.", arraySize);
//
//     for(u64 i = 0; i < arraySize; ++i)
//     {
//         gfPackInfo outInfo = {0};
//         u64        index   = objof[i].offset;
//
//         info.hash      = objof[i].hash;
//         info.index     = &index;
//         info.outInfo   = &outInfo;
//         info.firstCall = true;
//
//         GF_TRACE("resolving '"PRI_SV"' at offset %"PRIu64" from "
//                  "readCommitsFromOffsets...", ARG_SV(objof[i].hash), objof[i].offset);
//
//         if(!resolveObjRecurse(&info))
//         {
//             GF_ERROR("could not resolve '"PRI_SV"' recursively.",
//                      ARG_SV(objof[i].hash));
//             free(packFile.data);
//             return false;
//         }
//
//         if(outInfo.type != GF_OBJ_COMMIT)
//         {
//             GF_TRACE("'"PRI_SV"' is not a commit, but of type: %"PRIu8". skipping...",
//                      ARG_SV(objof[i].hash), outInfo.type);
//             continue;
//         }
//
//         GF_TRACE("resolved '"PRI_SV"' from readCommitsFromOffsets.",
//                  ARG_SV(objof[i].hash));
//
//         gfCommitInfo commit = {0};
//         StringView   hash   = pdSVCpy(objof[i].hash);
//
//         gfFreeCommit(&commit);
//         // readCommitFromPtr(outInfo.data, &commit, hash, outInfo.size);
//     }
//
//     return true;
// }

// f_internal void threadReadPackfile
// (
//     void *args
// ){
//     gfPackedThreadData *data = (gfPackedThreadData*)args;
//
//     gfRepository *repo   = data->repo;
//     StringView   idxPath = data->idxPath;
//     u08          oidSize = data->repo->oidSize;
//
//     BinBuffer idxFileBuf = pdReadBinFile(idxPath.data);
//     if(!idxFileBuf.data)
//     {
//         GF_ERROR("could not open .idx file: '"PRI_SV"'", ARG_SV(idxPath));
//         return;
//     }
//
//     bool v2 = true;
//     for(u08 i = 0; i < 4; ++i)
//     {
//         if((char)idxFileBuf.data[i] != idxV2Magic.data[i])
//         {
//             v2 = false;
//             break;
//         }
//     }
//
//     u64 index = 4;
//
//     char packBuf[GF_MAX_PATH];
//     idxPath.size -= 4;
//     pdSVConcat(idxPath, pdCstrSV(".pack"), packBuf);
//     idxPath.size += 4;
//
//     pdArr(gfObjectOffset) objof = 0;
//     pdArrReserve(objof, 128);
//
//     BinBuffer packFile = pdReadBinFile(packBuf);
//     if(!packFile.data)
//     {
//         GF_ERROR("failed to open pack file: '%s'", packBuf);
//         return;
//     }
//
//     if(v2)
//     {
//         GF_TRACE("reading .idx v2 file: '"PRI_SV"'", ARG_SV(idxPath));
//         objof = readIDXV2(idxFileBuf.data, &index, oidSize, packFile.size);
//     }
//     else
//     {
//         GF_TRACE("reading .idx v1 file: '"PRI_SV"'", ARG_SV(idxPath));
//         index = 0;
//         objof = readIDXV1(idxFileBuf.data, &index, oidSize, packFile.size);
//     }
//
//     pdArr(gfPackInfo) cache[256] = {0};
//     readCommitsFromOffsets(repo, packFile, objof, pdArrSize(objof), cache);
//
//     for(u16 i = 0; i < 256; ++i)
//     {
//         if(!cache[i])
//         {
//             continue;
//         }
//
//         u64 arrSize = pdArrSize(cache[i]);
//         for(u64 j = 0; j < arrSize; ++j)
//         {
//             if(cache[i][j].data)
//             {
//                 free(cache[i][j].data);
//             }
//         }
//
//         pdArrFree(cache[i]);
//     }
//
//     u64 arraySize = pdArrSize(objof);
//     for(u64 i = 0; i < arraySize; ++i)
//     {
//         pdSVFree(&objof[i].hash);
//     }
//     pdArrFree(objof);
//
//     free(idxFileBuf.data);
//     free(packFile.data);
// }

// f_internal bool findObjectInCommitGraph
// (
//     gfRepository *repo,
//     u08          *numericalHash,
//     u32          *position
// ){
//     if(!repo || !repo->commitGraphFile.data || !numericalHash || !position)
//     {
//         GF_ERROR("NULL repo, commitGraphFile, hash, or position.");
//         return false;
//     }
//
//     if(repo->oidSize != 20 && repo->oidSize != 32)
//     {
//         GF_ERROR("unsupported object ID size.");
//         return false;
//     }
//
//     if(!repo->commitGraphLayers || !pdArrSize(repo->commitGraphLayers))
//     {
//         GF_ERROR("commit-graph layers are empty.");
//         return false;
//     }
//
//     u64 arrSize = pdArrSize(repo->commitGraphLayers);
//     for(size layerIndex = 0; layerIndex < arrSize; ++layerIndex)
//     {
//         gfCommitGraphLayer *layer = &repo->commitGraphLayers[layerIndex];
//
//         if(layer->OIDFOffset > repo->commitGraphFile.size ||
//            repo->commitGraphFile.size - layer->OIDFOffset < 256u * 4u
//         ){
//             GF_ERROR("OIDF chunk out of bounds.");
//             return false;
//         }
//         else if(layer->OIDLOffset > repo->commitGraphFile.size ||
//                 layer->commitCount > (repo->commitGraphFile.size - layer->OIDLOffset) /
//                 repo->oidSize
//         ){
//             GF_ERROR("OIDL chunk out of bounds.");
//             return false;
//         }
//
//         u08 *graphOIDF = repo->commitGraphFile.data + layer->OIDFOffset;
//         u08 *graphOIDL = repo->commitGraphFile.data + layer->OIDLOffset;
//
//         u32 bucket = numericalHash[0];
//         u32 lo     = 0;
//         u32 hi     = 0;
//
//         if(bucket)
//         {
//             u08 *start = graphOIDF + (bucket - 1) * 4;
//             for(u08 i = 0; i < 4; ++i)
//             {
//                 lo |= (u32)start[i] << (8 * (3 - i));
//             }
//         }
//
//         u08 *start = graphOIDF + bucket * 4;
//         for(u08 i = 0; i < 4; ++i)
//         {
//             hi |= (u32)start[i] << (8 * (3 - i));
//         }
//
//         if(lo > hi || hi > layer->commitCount)
//         {
//             GF_ERROR("invalid commit-graph fanout values.");
//             return false;
//         }
//
//         u32 left  = lo;
//         u32 right = hi;
//
//         while(left < right)
//         {
//             u32 mid    = left + (right - left) / 2;
//             u08 *maybe = graphOIDL + (u64)mid * repo->oidSize;
//
//             if(memcmp(maybe, numericalHash, repo->oidSize) < 0)
//             {
//                 left = mid + 1;
//             }
//             else
//             {
//                 right = mid;
//             }
//         }
//
//         if(left < hi && !memcmp(graphOIDL + (u64)left * repo->oidSize,
//                                 numericalHash, repo->oidSize)
//         ){
//             u64 globalPosition = layer->baseCommitCount + left;
//
//             if(globalPosition > 0xFFFFFFFF)
//             {
//                 GF_ERROR("commit position is out of range.");
//                 return false;
//             }
//
//             *position = (u32)globalPosition;
//             return true;
//         }
//     }
//
//     return false;
// }

// f_internal pdArr(gfObjectOffset) readObjectsFromMIDX
// (
//     gfRepository          *repo,
//     StringView            head,
//     pdArr(gfObjectOffset) objof
// ){
//     GF_ASSERT(repo->midxFile.data && repo->midxFile.size,
//               "repo->midxFile is NULL.");
//     GF_ASSERT(repo->commitGraphFile.data && repo->commitGraphFile.size,
//               "repo->commitGraphFile is NULL.");
//     GF_ASSERT(pdArrSize(repo->commitGraphLayers),
//               "repo->commitGraphLayers is empty.");
//     GF_ASSERT(head.data && head.size, "HEAD is NULL.");
//
//     if((repo->oidSize != 20 && repo->oidSize != 32) ||
//        head.size != repo->oidSize * 2
//     ){
//         GF_ERROR("HEAD hash length does not match repository object ID size.");
//         return 0;
//     }
//
//     u08 *headHash = malloc(repo->oidSize);
//     if(!headHash)
//     {
//         GF_ERROR("couldn't allocate HEAD hash.");
//         return 0;
//     }
//
//     for(u08 i = 0; i < repo->oidSize; ++i)
//     {
//         headHash[i] = gfTwoCharsToByte(head.data[i * 2], head.data[i * 2 + 1]);
//     }
//
//     u64 totalCommitCount = 0;
//     for(size i = 0; i < pdArrSize(repo->commitGraphLayers); ++i)
//     {
//         totalCommitCount += repo->commitGraphLayers[i].commitCount;
//     }
//
//     if(!totalCommitCount || totalCommitCount > 0xffffffffu)
//     {
//         GF_ERROR("invalid commit count in commit-graph.");
//         free(headHash);
//         return 0;
//     }
//
//     u32 headPosition = 0;
//
//     if(!findObjectInCommitGraph(repo, headHash, &headPosition))
//     {
//         GF_TRACE("couldn't find HEAD in the commit graph.");
//         free(headHash);
//         return 0;
//     }
//
//     GF_TRACE("found HEAD in commit graph at position: %"PRIu32, headPosition);
//
//     u08 *visited = calloc(totalCommitCount, sizeof(u08));
//     u32 *stack   = malloc((size)totalCommitCount * sizeof(u32));
//     if(!visited || !stack)
//     {
//         GF_ERROR("couldn't allocate commit-graph walk state.");
//         free(visited);
//         free(stack);
//         free(headHash);
//         return 0;
//     }
//
//     pdArr(u08*) hashes = 0;
//
//     size stackSize = 0;
//     visited[headPosition] = 1;
//     stack[stackSize++] = headPosition;
//
//     while(stackSize)
//     {
//         u32 position = stack[--stackSize];
//         gfCommitGraphLayer *layer = 0;
//
//         for(size i = 0; i < pdArrSize(repo->commitGraphLayers); ++i)
//         {
//             gfCommitGraphLayer *maybeLayer = &repo->commitGraphLayers[i];
//
//             if(position >= maybeLayer->baseCommitCount &&
//                position < maybeLayer->baseCommitCount + maybeLayer->commitCount
//             ){
//                 layer = maybeLayer;
//                 break;
//             }
//         }
//
//         if(!layer)
//         {
//             GF_ERROR("commit position is not in a commit-graph layer.");
//             return false;
//         }
//
//         u32 localPosition = (u32)(position - layer->baseCommitCount);
//
//         u08 *graphOIDL = repo->commitGraphFile.data + layer->OIDLOffset;
//         u08 *graphCDAT = repo->commitGraphFile.data + layer->CDATOffset;
//
//         u08 *oid = graphOIDL + (u64)localPosition * repo->oidSize;
//         pdArrPush(hashes, oid);
//
//         u08 *commitData = graphCDAT + (u64)localPosition * (repo->oidSize + 16) +
//                           repo->oidSize;
//
//         u32 parent1 = 0;
//         u32 parent2 = 0;
//
//         for(u08 i = 0; i < 4; ++i)
//         {
//             parent1 |= (u32)commitData[i] << (8 * (3 - i));
//             parent2 |= (u32)commitData[4 + i] << (8 * (3 - i));
//         }
//
//         if(parent1 != 0x70000000 && parent1 < totalCommitCount && !visited[parent1])
//         {
//             visited[parent1] = 1;
//             stack[stackSize++] = parent1;
//         }
//
//         if(parent2 != 0x70000000)
//         {
//             if(parent2 & 0x80000000)
//             {
//                 if(!layer->EDGEOffset)
//                 {
//                     GF_ERROR("commit has EDGE parents but no EDGE chunk.");
//                     return false;
//                 }
//
//                 u32 edgeIndex = parent2 & 0x7fffffff;
//
//                 for(;;)
//                 {
//                     u64 edgeOffset = layer->EDGEOffset + (u64)edgeIndex * 4;
//
//                     if(edgeOffset + 4 > repo->commitGraphFile.size)
//                     {
//                         GF_ERROR("commit-graph EDGE entry is out of bounds.");
//                         return false;
//                     }
//
//                     u32 edge = 0;
//                     u08 *edgeData =
//                         repo->commitGraphFile.data + edgeOffset;
//
//                     for(u08 i = 0; i < 4; ++i)
//                     {
//                         edge |= (u32)edgeData[i] << (8 * (3 - i));
//                     }
//
//                     u32 parent = edge & 0x7fffffff;
//                     bool lastParent = (edge & 0x80000000) != 0;
//
//                     if(parent < totalCommitCount && !visited[parent])
//                     {
//                         visited[parent] = 1;
//                         stack[stackSize++] = parent;
//                     }
//
//                     if(lastParent)
//                     {
//                         break;
//                     }
//
//                     if(edgeIndex == 0x7fffffff)
//                     {
//                         GF_ERROR("commit-graph EDGE index overflow.");
//                         return false;
//                     }
//
//                     ++edgeIndex;
//                 }
//             }
//             else if(parent2 < totalCommitCount && !visited[parent2])
//             {
//                 visited[parent2] = 1;
//                 stack[stackSize++] = parent2;
//             }
//         }
//     }
//
//     for(size h = 0; h < pdArrSize(hashes); ++h)
//     {
//         u08 *numericalHash = hashes[h];
//         u64 offset         = 0;
//         u32 packFileID     = 0;
//
//         if(!findObjectInMIDX(repo, numericalHash, &packFileID, &offset))
//         {
//             GF_ERROR("couldn't find hash in MIDX.");
//             continue;
//         }
//
//         char hashBuf[repo->oidSize * 2];
//         gfValueToHexString(numericalHash, repo->oidSize, hashBuf);
//
//         StringView hash;
//         hash.data = hashBuf;
//         hash.size = repo->oidSize * 2;
//
//         gfObjectOffset pair;
//         pair.packFileID = packFileID;
//         pair.offset     = offset;
//         pair.hash       = pdSVCpy(hash);
//
//         pdArrPush(objof, pair);
//     }
//
//     pdArrSortStructs(objof, packFileID);
//
//     free(headHash);
//     free(visited);
//     free(stack);
//     pdArrFree(hashes);
//     return objof;
// }

// f_internal void readCommitGraphFile
// (
//     gfRepository *repo,
//     StringView   head,
//     BinBuffer    graphFile
// ){
//     u64 index = 0;
//     for(; index < 4; ++index)
//     {
//         if(graphFile.data[index] != magicCGPH[index])
//         {
//             GF_ERROR("commit-graph header mismatch.");
//             return;
//         }
//     }
//
//     u08 version    = graphFile.data[index++];
//     u08 objID      = graphFile.data[index++];
//     u08 numChunks  = graphFile.data[index++];
//     u08 baseGraphs = graphFile.data[index++];
//
//     if(version != 1)
//     {
//         GF_ERROR("unsupported commit-graph version (%"PRIu8").", version);
//         return;
//     }
//
//     if(objID == 1 && head.size != 40)
//     {
//         GF_ERROR("objID mismatch (SHA-1) with hash length (%"PRIu64")", head.size);
//         return;
//     }
//     else if(objID == 2 && head.size != 64)
//     {
//         GF_ERROR("objID mismatch (SHA-256) with hash length (%"PRIu64")", head.size);
//         return;
//     }
//
//     u64 tableEnd = 8 + ((u64)numChunks + 1) * 12;
//     if(tableEnd > graphFile.size - repo->oidSize)
//     {
//         GF_ERROR("commit-graph chunk table is out of bounds.");
//         return;
//     }
//
//     gfCommitGraphLayer layer = {0};
//     layer.fileOffset     = repo->commitGraphFile.size;
//     layer.fileSize       = graphFile.size;
//     layer.baseGraphCount = baseGraphs;
//
//     index = 8;
//     for(u08 i = 0; i < numChunks + 1; ++i)
//     {
//         StringView chunkName;
//         chunkName.data = (const char *)(graphFile.data + index);
//         chunkName.size = 4;
//
//         index += 4;
//
//         u64 offset = 0;
//         for(u08 j = 0; j < 8; ++j)
//         {
//             offset |= (u64)graphFile.data[index++] << (8 * (7 - j));
//         }
//
//         if(offset > graphFile.size - repo->oidSize)
//         {
//             GF_ERROR("commit-graph chunk offset is out of bounds.");
//             return;
//         }
//
//         if(pdSVSame(chunkName, OIDF))
//         {
//             layer.OIDFOffset = layer.fileOffset + offset;
//         }
//         else if(pdSVSame(chunkName, OIDL))
//         {
//             layer.OIDLOffset = layer.fileOffset + offset;
//         }
//         else if(pdSVSame(chunkName, CDAT))
//         {
//             layer.CDATOffset = layer.fileOffset + offset;
//         }
//         else if(pdSVSame(chunkName, EDGE))
//         {
//             layer.EDGEOffset = layer.fileOffset + offset;
//         }
//         else if(pdSVSame(chunkName, BASE))
//         {
//             layer.BASEOffset = layer.fileOffset + offset;
//         }
//     }
//
//     u64 localOIDF = layer.OIDFOffset - layer.fileOffset;
//
//     for(u08 i = 0; i < 4; ++i)
//     {
//         layer.commitCount |= (u32)graphFile.data[localOIDF + 255 * 4 + i] <<
//                                   (8 * (3 - i));
//     }
//
//     if(repo->commitGraphLayers)
//     {
//         for(size i = 0; i < pdArrSize(repo->commitGraphLayers); ++i)
//         {
//             layer.baseCommitCount += repo->commitGraphLayers[i].commitCount;
//         }
//     }
//
//     u64 newSize  = repo->commitGraphFile.size + graphFile.size;
//     u08 *newData = realloc(repo->commitGraphFile.data, newSize);
//     if(!newData)
//     {
//         GF_ERROR("couldn't allocate combined commit-graph buffer.");
//         return;
//     }
//
//     repo->commitGraphFile.data = newData;
//     memcpy(repo->commitGraphFile.data + layer.fileOffset, graphFile.data,
//            graphFile.size);
//     repo->commitGraphFile.size = newSize;
//
//     pdArrPush(repo->commitGraphLayers, layer);
//
//     GF_TRACE("commit-graph layer has %"PRIu32" commits.", layer.commitCount);
// }

// f_internal void readCommitGraph
// (
//     gfRepository *repo,
//     StringView   head
// ){
//     char pathBuf[GF_MAX_PATH];
//     StringView singleGraph = pdSVConcat(repo->path,
//                                         pdCstrSV("/.git/objects/info/commit-graph"),
//                                         pathBuf);
//
//     if(singleGraph.size >= GF_MAX_PATH)
//     {
//         GF_ERROR("commit-graph path is too long.");
//         return;
//     }
//     pathBuf[singleGraph.size] = '\0';
//
//     if(pdVerifyPath(singleGraph) == PD_TYPE_FILE)
//     {
//         GF_TRACE("found commit-graph file under '"PRI_SV"'", ARG_SV(singleGraph));
//
//         BinBuffer graphFile = pdReadBinFile(pathBuf);
//         if(!graphFile.data)
//         {
//             GF_ERROR("couldn't read commit-graph file.");
//             return;
//         }
//
//         readCommitGraphFile(repo, head, graphFile);
//
//         free(graphFile.data);
//         return;
//     }
//
//     char dirBuf[GF_MAX_PATH];
//     StringView graphDir = pdSVConcat(repo->path,
//                                      pdCstrSV("/.git/objects/info/commit-graphs/"),
//                                      dirBuf);
//
//     if(graphDir.size >= GF_MAX_PATH)
//     {
//         GF_ERROR("commit-graphs directory path is too long.");
//         return;
//     }
//     dirBuf[graphDir.size] = '\0';
//
//     if(pdVerifyPath(graphDir) != PD_TYPE_DIRECTORY)
//     {
//         GF_TRACE("no commit-graph found.");
//         return;
//     }
//
//     char chainBuf[GF_MAX_PATH];
//     StringView chainPath = pdSVConcat(graphDir, pdCstrSV("commit-graph-chain"),
//                                       chainBuf);
//
//     if(chainPath.size >= GF_MAX_PATH)
//     {
//         GF_ERROR("commit-graph chain path is too long.");
//         return;
//     }
//     chainBuf[chainPath.size] = '\0';
//
//     if(pdVerifyPath(chainPath) != PD_TYPE_FILE)
//     {
//         GF_ERROR("commit-graphs directory has no commit-graph-chain file.");
//         return;
//     }
//
//     BinBuffer chainFile = pdReadBinFile(chainBuf);
//     if(!chainFile.data)
//     {
//         GF_ERROR("couldn't read commit-graph-chain file.");
//         return;
//     }
//
//     char lineBuf[4096];
//
//     String line;
//     line.data = lineBuf;
//     line.size = GF_MAX_PATH;
//
//     StringView chainSV;
//     chainSV.data = (const char *)chainFile.data;
//     chainSV.size = chainFile.size;
//
//     size index = 0;
//     while(index < chainSV.size)
//     {
//         pdSVReadLine(chainSV, &index, &line, GF_MAX_PATH);
//         if(!line.size)
//         {
//             continue;
//         }
//
//         if(line.size != head.size)
//         {
//             GF_ERROR("commit-graph chain hash has unexpected length.");
//             free(chainFile.data);
//             return;
//         }
//
//         size graphPathSize = graphDir.size + 6 + line.size + 6;
//         if(graphPathSize >= GF_MAX_PATH)
//         {
//             GF_ERROR("commit-graph file path is too long.");
//             free(chainFile.data);
//             return;
//         }
//
//         memcpy(pathBuf, dirBuf, graphDir.size);
//         memcpy(pathBuf + graphDir.size, "graph-", 6);
//         memcpy(pathBuf + graphDir.size + 6, line.data, line.size);
//         memcpy(pathBuf + graphDir.size + 6 + line.size, ".graph", 6);
//         pathBuf[graphPathSize] = '\0';
//
//         StringView graphPath;
//         graphPath.data = pathBuf;
//         graphPath.size = graphPathSize;
//
//         if(pdVerifyPath(graphPath) != PD_TYPE_FILE)
//         {
//             GF_ERROR("commit-graph chain references a missing graph file.");
//             free(chainFile.data);
//             return;
//         }
//
//         BinBuffer graphFile = pdReadBinFile(pathBuf);
//         if(!graphFile.data)
//         {
//             GF_ERROR("couldn't read commit-graph layer.");
//             free(chainFile.data);
//             return;
//         }
//
//         readCommitGraphFile(repo, head, graphFile);
//         free(graphFile.data);
//     }
//
//     if(!pdArrSize(repo->commitGraphLayers))
//     {
//         GF_ERROR("commit-graph-chain contains no graph files.");
//     }
//
//     free(chainFile.data);
// }

// NOTE: really shouldn't need this.
// f_internal bool resolveFromPackfiles
// (
//     gfRepository          *repo,
//     BinBuffer             head,
//     pdArr(gfObjectOffset) objof
// ){
//     readMIDX(repo, head);
//     readCommitGraph(repo, head);
//
//     pdArr(gfPackInfo) cache[256] = {0};
//     if(repo->midxFile.data && repo->commitGraphFile.data)
//     {
//         objof = readObjectsFromMIDX(repo, head, objof);
//         if(objof)
//         {
//             size count = pdArrSize(objof);
//             size start = 0;
//
//             for(size i = 0; i < pdArrSize(repo->packFiles); ++i)
//             {
//                 size end     = start + 1;
//                 u32  startID = objof[start].packFileID;
//
//                 if(startID > i)
//                 {
//                     i = startID;
//                 }
//
//                 while(end < count && startID == objof[end].packFileID)
//                 {
//                     ++end;
//                 }
//
//                 gfObjectOffset *objofSlice = objof + start;
//
//                 GF_TRACE("reading %"PRIu64" objects from packfile.", end - start);
//
//                 if(!readCommitsFromOffsets(repo, repo->packFiles[startID], objofSlice,
//                                            end - start, cache)
//                 ){
//                     GF_ERROR("failed to read commits from offsets.");
//                     return false;
//                 }
//
//                 start = end;
//
//                 if(startID == pdArrSize(repo->packFiles))
//                 {
//                     break;
//                 }
//             }
//
//             for(u16 i = 0; i < 256; ++i)
//             {
//                 if(!cache[i])
//                 {
//                     continue;
//                 }
//
//                 u64 arrSize = pdArrSize(cache[i]);
//                 for(u64 j = 0; j < arrSize; ++j)
//                 {
//                     if(cache[i][j].data)
//                     {
//                         free(cache[i][j].data);
//                     }
//                 }
//
//                 pdArrFree(cache[i]);
//             }
//
//             size arrSize = pdArrSize(objof);
//             for(size i = 0; i < arrSize; ++i)
//             {
//                 pdSVFree(&objof[i].hash);
//             }
//
//             pdArrFree(objof);
//
//             return true;
//         }
//     }
//
//     GF_TRACE("fallback to reading all packfiles manually.");
//
//     if(!repo->fileCount)
//     {
//         GF_TRACE("found no files in .git/objects/pack folder.");
//         return false;
//     }
//     GF_TRACE("found %"PRIu32" files in .git/objects/pack folder.", repo->fileCount);
//
//     StringView fileBuf[repo->fileCount];
//     for(u32 i = 0; i < repo->fileCount; ++i)
//     {
//         fileBuf[i].data = 0;
//         fileBuf[i].size = 0;
//     }
//
//     gfThread threads[repo->fileCount];
//     gfPackedThreadData threadData[repo->fileCount];
//     gfThreadLock tableLocks[256] = {0};
//     char tmpBufs[repo->fileCount * GF_MAX_PATH];
//
//     #ifdef BUILD_WINDOWS
//         for(u16 i = 0; i < 256; ++i)
//         {
//             InitializeSRWLock(&tableLocks[i]);
//         }
//     #endif
//
//     char packBuf[GF_MAX_PATH];
//     StringView packIdent = pdCstrSV("/.git/objects/pack/");
//     StringView gitPACK   = pdSVConcat(repo->path, packIdent, packBuf);
//
//     bool dispatched[repo->fileCount];
//
//     pdSVSeparateByDelim(repo->fileList, fileBuf, ';', repo->fileCount);
//     for(u32 i = 0; i < repo->fileCount; ++i)
//     {
//         if(pdSVFind(idxIdent, fileBuf[i]))
//         {
//             StringView idxPath = pdSVConcat(gitPACK, fileBuf[i],
//                                             &tmpBufs[i * GF_MAX_PATH]);
//             threadData[i].id         = i + repo->repoCount;
//             threadData[i].idxPath    = idxPath;
//             threadData[i].tableLocks = tableLocks;
//             threadData[i].repo       = repo;
//
//             GF_TRACE("dispatching thread #%"PRIu32".", i);
//             gfDispatchThread(&threads[i], (void*)threadReadPackfile, &threadData[i]);
//             dispatched[i] = true;
//         }
//         else
//         {
//             dispatched[i] = false;
//         }
//     }
//
//     for(u32 i = 0; i < repo->fileCount; ++i)
//     {
//         if(!dispatched[i])
//         {
//             continue;
//         }
//
//         GF_TRACE("waiting on thread #%u", i);
//         gfWaitThread(threads[i]);
//     }
//
//     return true;
// }

bool gfReadObjectByHash
(
    gfRepository *repo,
    BinBuffer    hash,
    gfCommitInfo *commit
){
    if(!commit)
    {
        GF_ERROR("commit that was passed is nullptr.");
        return false;
    }

    GF_ASSERT(repo->path.data && repo->path.size, "cannot open null repository.");

    GF_ASSERT(hash.data, "cannot lookup commit with no hash.");

    gfFreeCommit(commit);

    u32 packID = 0;
    u64 offset = 0;

    if(findObjectInMIDX(repo, hash, &packID, &offset))
    {
        gfPackInfo        outInfo    = {0};
        pdArr(gfPackInfo) cache[256] = {0};

        gfRecurseInfo info = {0};
        info.repo       = repo;
        info.packFileID = packID;
        info.hash       = hash;
        info.cache      = cache;
        info.index      = &offset;
        info.outInfo    = &outInfo;
        info.firstCall  = true;

        if(!resolveObjRecurse(&info))
        {
            GF_ERROR("failed to resolve commit recursively.");
            return false;
        }

        GF_ASSERT(outInfo.type == GF_OBJ_COMMIT, "resolved a non-commit object.");

        return readCommitFromPtr(outInfo.data, commit, hash, outInfo.size);
    }

    if(!readCommitFromDisk(repo, hash, commit))
    {
        char textualBuf[repo->oidSize * 2];

        StringView textualHash;
        textualHash.data = textualBuf;
        textualHash.size = repo->oidSize * 2;

        gfValueToHexString(hash.data, repo->oidSize, textualBuf);

        GF_ERROR("could not find commit with hash '"PRI_SV"' anywhere.",
                 ARG_SV(textualHash));
        return false;
    }

    return true;
}

bool gfRevwalkNext
(
    gfRepository       *repo,
    gfCommitInfo       *commit,
    pdStack(BinBuffer) pending,
    pdArr(BinBuffer*)  visited
){
    if(commit->parentHashes)
    {
        while(pdStackSize(commit->parentHashes))
        {
            BinBuffer parent = {0};
            pdStackPop(commit->parentHashes, parent);
            pdStackPush(pending, parent);
        }
    }

    if(!pending || !pdStackSize(pending))
    {
        return false;
    }

    BinBuffer nextHash = {0};
    pdStackPop(pending, nextHash);
    if(!gfReadObjectByHash(repo, nextHash, commit))
    {
        return false;
    }
    pdArrPush(visited[*(u08*)nextHash.data], nextHash);

    return true;
}

// FIXME: allow handling .git FILE that points to a worktree's git directory.
void gfInitRepository
(
    gfRepository *repo,
    gfCommitInfo *head
){
    char packBuf[GF_MAX_PATH];
    char confBuf[GF_MAX_PATH];
    char absoluteBuf[GF_MAX_PATH];

    StringView absolute = pdExpandPath(repo->path, absoluteBuf);
    repo->path = pdSVCpy(absolute);

    StringView gitPACK = pdCstrSV("/.git/objects/pack/");
    StringView gitHEAD = pdCstrSV("/.git/HEAD");
    StringView gitCONF = pdCstrSV("/.git/config");

    gitPACK = pdSVConcat(absolute, gitPACK, packBuf);
    gitHEAD = pdSVConcat(absolute, gitHEAD, absoluteBuf);
    gitCONF = pdSVConcat(absolute, gitCONF, confBuf);

    StringView gitOBJ = gitPACK;
    gitOBJ.size -= 5;

    GF_TRACE("resolved head of '"PRI_SV"' to '"PRI_SV"'",
             ARG_SV(repo->path), ARG_SV(gitHEAD));

    if(pdVerifyPath(gitOBJ) != PD_TYPE_DIRECTORY)
    {
        GF_TRACE("repository has no object folder in "PRI_SV".", ARG_SV(gitOBJ));
        return;
    }

    char *listBuf = calloc(512 + GF_MAX_PATH, 1);
    repo->fileList         = pdListFiles(gitPACK, listBuf);
    repo->fileList.mallocd = true;
    repo->fileCount        = pdSVCountByDelim(repo->fileList, ';');
    repo->oidSize          = 20;

    StringView configFile = pdSVReadFile(confBuf);
    if(!configFile.data)
    {
        GF_WARN("could not read git config from '%s' to determine object ID size. "
                "Assuming 20 bytes.", confBuf);
    }
    else
    {
        char lineBuf[GF_MAX_PATH] = {0};

        u64    index = 0;
        String line  = pdCstrStr(lineBuf);
        while(pdSVReadLine(configFile, &index, &line, GF_MAX_PATH))
        {
            const char *objFormLoc = pdSVFind(objFormatIdent, *((StringView*)&line));
            if(objFormLoc)
            {
                StringView lineSV = pdCstrSV(objFormLoc + objFormatIdent.size);
                if(pdSVFind(sha256Ident, lineSV))
                {
                    repo->oidSize = 32;
                }
            }
        }
    }

    readMIDX(repo);

    StringView readHead = pdSVReadFile(absoluteBuf);
    StringView toFree   = readHead;
    if(!readHead.data)
    {
        GF_WARN("couldn't read HEAD file.");
        pdSVFree(&configFile);
        return;
    }

    GF_TRACE("readHead: '"PRI_SV"'", ARG_SV(readHead));

    const char *refLoc = pdSVFind(refIdent, readHead);
    if(!refLoc || !(refLoc == readHead.data))
    {
        GF_TRACE("identified HEAD: '"PRI_SV"'", ARG_SV(readHead));

        u08 hashBuf[repo->oidSize];
        gfHexStringToValue(readHead.data, repo->oidSize, hashBuf);

        BinBuffer hash;
        hash.data = hashBuf;
        hash.size = repo->oidSize;

        gfReadObjectByHash(repo, hash, head);
    }
    else
    {
        readHead.data += 5;
        readHead.size -= 6;
        GF_TRACE("identified HEAD ref: '"PRI_SV"'", ARG_SV(readHead));

        StringView ref = pdCstrSV("/.git/");
        char refBuf[GF_MAX_PATH];
        char headBuf[GF_MAX_PATH];

        ref      = pdSVConcat(ref, readHead, refBuf);
        readHead = pdSVConcat(repo->path, ref, headBuf);

        GF_TRACE("opening ref under '"PRI_SV"'...", ARG_SV(readHead));

        u08 hashBuf[repo->oidSize];
        BinBuffer hash = {0};

        StringView headFile;

        if(pdVerifyPath(readHead))
        {
            headFile = pdSVReadFile(headBuf);
            if(!headFile.data)
            {
                GF_ERROR("failed to open file: '%s'", headBuf);
            }

            gfHexStringToValue(headFile.data, repo->oidSize, hashBuf);
            GF_TRACE("identified HEAD: '"PRI_SV"'", ARG_SV(headFile));
        }
        else
        {
            char lineBuf[GF_MAX_PATH];
            char packedHeadBuf[GF_MAX_PATH];

            StringView packedHead = pdSVConcat(repo->path, packedHeadIdent,
                                               packedHeadBuf);
            headFile = pdSVReadFile(packedHeadBuf);
            if(!headFile.data)
            {
                GF_ERROR("found ref neither under '"PRI_SV"' nor in '"PRI_SV"'.",
                         ARG_SV(readHead), ARG_SV(packedHead));
                return;
            }

            String line = {0};
            line.data = lineBuf;
            line.size = GF_MAX_PATH;

            bool found = false;
            u64 index = 0;
            while(index < headFile.size)
            {
                pdSVReadLine(headFile, &index, &line, GF_MAX_PATH);
                StringView path = pdCstrSV(lineBuf + repo->oidSize * 2 + 1);

                if(pdSVSame(path, headPackedIdent))
                {
                    gfHexStringToValue(path.data, repo->oidSize, hashBuf);
                    GF_TRACE("identified HEAD: '"PRI_SV"'", ARG_SV(line));
                    found = true;
                    break;
                }
            }

            if(!found)
            {
                GF_ERROR("couldn't actually find packed ref HEAD.");
            }
        }

        hash.data = hashBuf;
        hash.size = repo->oidSize;

        gfReadObjectByHash(repo, hash, head);
        pdSVFree(&headFile);
    }

    // FIXME: it's already bad here.
    GF_TRACE("TESTING: (leaving gfInitRepository):");
    for(u08 i = 0; i < repo->oidSize; ++i)
    {
        GF_TRACE("0x%x", head->parentHashes[0].data[i]);
    }

    pdSVFree(&configFile);
    pdSVFree(&toFree);
}
