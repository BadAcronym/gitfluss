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
s_global const StringView OOFF            = { .size = 4,  .data = "OOFF"              };
s_global const StringView LOFF            = { .size = 4,  .data = "LOFF"              };
s_global const StringView RIDX            = { .size = 4,  .data = "RIDX"              };
s_global const StringView idxV2Magic      = { .size = 4,  .data = "\377tOc"           };
s_global const StringView packIdent       = { .size = 5,  .data = ".pack"             };
s_global const StringView authorIdent     = { .size = 6,  .data = "author"            };
s_global const StringView parentIdent     = { .size = 6,  .data = "parent"            };
s_global const StringView sha256Ident     = { .size = 6,  .data = "sha256"            };
s_global const StringView committerIdent  = { .size = 9,  .data = "committer"         };
s_global const StringView objFormatIdent  = { .size = 14, .data = "objectFormat ="    };
s_global const StringView gitObjectFolder = { .size = 14, .data = "/.git/objects/"    };
s_global const StringView headPackedIdent = { .size = 15, .data = "refs/heads/main"   };
s_global const StringView packedHeadIdent = { .size = 17, .data = "/.git/packed-refs" };

s_global const char *magicMIDX = "MIDX";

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
        for(size i = 0; i < pdStackSize(commit->parentHashes); ++i)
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

    String line = {0};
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

            BinBuffer numericalParent = {0};
            numericalParent.data = parentBuf;
            numericalParent.size = hash.size;

            gfHexStringToValue(line.data, (u08)hash.size, parentBuf);

            pdStackPush(commit->parentHashes, numericalParent);
        }
        else if(pdSVFind(authorIdent, *((StringView*)&line)) == line.data)
        {
            const char *karatLoc = pdSVFind(spaceKarat, *((StringView*)&line));

            StringView authorName = {0};
            authorName.data = line.data + authorIdent.size + 1;
            authorName.size = (u64)(karatLoc - authorName.data);

            line.data = line.data + authorName.size;
            line.size -= authorName.size + 2;

            const char *karatEndLoc = pdSVFind(karatSpace, *((StringView*)&line));

            StringView authorMail = {0};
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

            StringView committerName = {0};
            committerName.data = line.data + committerIdent.size + 1;
            committerName.size = (u64)(karatLoc - committerName.data);

            line.data = line.data + committerName.size;
            line.size -= committerName.size + 2;

            const char *karatEndLoc = pdSVFind(karatSpace, *((StringView*)&line));

            StringView committerMail = {0};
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

    GF_TRACE("read commit:");
    GF_TRACE("commit->summary:       '"PRI_SV"'", ARG_SV(commit->summary));

    #ifdef GF_PRI_TRACE
        char hashBuf[commit->hash.size * 2];
        StringView printedHash = {0};
        printedHash.data = hashBuf;
        printedHash.size = commit->hash.size * 2;

        if(commit->parentHashes && pdStackSize(commit->parentHashes))
        {
            for(size i = 0; i < pdArrSize(commit->parentHashes); ++i)
            {
                gfValueToHexString(commit->parentHashes[i].data,
                                   (u08)commit->hash.size, hashBuf);
                GF_TRACE("commit->parentHash:    '"PRI_SV"'",
                         ARG_SV(printedHash));
            }
        }

        gfValueToHexString(commit->hash.data, (u08)commit->hash.size, hashBuf);
    #endif

    GF_TRACE("commit->hash:          '"PRI_SV"'", ARG_SV(printedHash));

    GF_TRACE("commit->authorName:    '"PRI_SV"'", ARG_SV(commit->authorName));
    GF_TRACE("commit->authorMail:    '"PRI_SV"'", ARG_SV(commit->authorMail));
    GF_TRACE("commit->committerName: '"PRI_SV"'", ARG_SV(commit->committerName));
    GF_TRACE("commit->committerMail: '"PRI_SV"'", ARG_SV(commit->committerMail));
    GF_TRACE("commit->authorTime:    %"PRIu64,    commit->authorTime);
    GF_TRACE("commit->committerTime: %"PRIu64,    commit->committerTime);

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

    BinBuffer commitFile = pdBBReadFile(pathBuf);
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

    BinBuffer zlibBuf = pdBBReadFile(pathBuf);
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

    if(midxCount != 0)
    {
        GF_ERROR("expected midxCount to be 0.");
    }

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

                BinBuffer packFile = pdBBReadFile(packBuf);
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
        BinBuffer midxFile = pdBBReadFile(midx.data);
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
    u64 entryStart = *info->index;

    GF_ASSERT(info->repo->caches, "no caches were intialized.");

    pdArr(gfPackInfo*) cache = info->repo->caches[0].objects;

    u08 *packFile = info->fallbackPackfile.data;
    u64 fileSize  = info->fallbackPackfile.size;

    if(!info->fallbackPackfile.data)
    {
        cache    = info->repo->caches[info->packFileID].objects;
        packFile = info->repo->packFiles[info->packFileID].data;
        fileSize = info->repo->packFiles[info->packFileID].size;
    }

    u64        *index   = info->index;
    u08        oidSize  = info->repo->oidSize;
    gfPackInfo *outInfo = info->outInfo;

    outInfo->offset = entryStart;

    u08 lastTwo = entryStart & 0xFF;
    pdArr(gfPackInfo)arr = cache ? cache[lastTwo] : 0;
    if(arr && entryStart != U64MAX)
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

        u32 packID = 0;
        u64 offset = 0;

        if(!findObjectInMIDX(info->repo, info->hash, &packID, &offset))
        {
            return resolveObjOnDisk(info);
        }

        if(offset >= info->repo->packFiles[packID].size)
        {
            GF_ERROR("MIDX returned an invalid offset %"PRIu64" for pack %"PRIu32".",
                     offset, packID);
            return false;
        }

        u32       savedPackID = info->packFileID;
        u64      *savedIndex  = info->index;
        BinBuffer savedHash   = info->hash;
        bool      savedFirst  = info->firstCall;

        info->packFileID = packID;
        info->index      = &offset;

        bool ok = resolveObjRecurse(info);

        info->packFileID = savedPackID;
        info->index      = savedIndex;
        info->hash       = savedHash;
        info->firstCall  = savedFirst;

        if(!ok)
        {
            GF_ERROR("could not resolve REF_DELTA base by OID.");
            return false;
        }

        return true;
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

f_internal bool findObjectInIDX
(
    BinBuffer idxFile,
    BinBuffer hash,
    u64       *offset
){
    for(u08 i = 0; i < 4; ++i)
    {
        if((char)idxFile.data[i] != idxV2Magic.data[i])
        {
            GF_WARN("idx V1 files unhandled.");
            return false;
        }
    }

    u64 fanoutOffset = 8;
    u64 oidTable     = fanoutOffset + 256 * 4;
    u64 oidLen       = hash.size;

    u08 bucket = hash.data[0];

    u32 lo = 0;
    u32 hi = 0;

    if(bucket)
    {
        u08 *start = idxFile.data + fanoutOffset + (u64)(bucket - 1) * 4;
        for(u08 i = 0; i < 4; ++i)
        {
            lo |= (u32)start[i] << (8 * (3 - i));
        }
    }

    u08 *start = idxFile.data + fanoutOffset + (u64)bucket * 4;
    for(u08 i = 0; i < 4; ++i)
    {
        hi |= (u32)start[i] << (8 * (3 - i));
    }

    u08 *countEntry = idxFile.data + fanoutOffset + 255 * 4;
    u32 count = 0;
    for(u08 i = 0; i < 4; ++i)
    {
        count |= (u32)countEntry[i] << (8 * (3 - i));
    }

    u64 trailerSize = 2 * oidLen;
    if(idxFile.size < trailerSize)
    {
        GF_ERROR("IDX file is truncated.");
        return false;
    }

    u64 trailerStart = idxFile.size - trailerSize;
    u64 crcTable     = oidTable + (u64)count * oidLen;
    u64 offTable     = crcTable + (u64)count * 4;
    u64 largeTable   = offTable + (u64)count * 4;

    if(oidTable > trailerStart || crcTable > trailerStart   ||
       offTable > trailerStart || largeTable > trailerStart ||
       hi > count || lo > hi
    ){
        GF_ERROR("IDX tables are out of bounds.");
        return false;
    }

    u32 left  = lo;
    u32 right = hi;

    while(left < right)
    {
        u32 mid = left + (right - left) / 2;
        u08 *maybe = idxFile.data + oidTable + (u64)mid * oidLen;

        if(memcmp(maybe, hash.data, oidLen) < 0)
        {
            left = mid + 1;
        }
        else
        {
            right = mid;
        }
    }

    if(left >= hi ||
       memcmp(idxFile.data + oidTable + (u64)left * oidLen, hash.data, oidLen)
    ){
        return false;
    }

    u08 *entry = idxFile.data + offTable + (u64)left * 4;
    u32 packedOffset = 0;

    for(u08 i = 0; i < 4; ++i)
    {
        packedOffset |= (u32)entry[i] << (8 * (3 - i));
    }

    if(packedOffset & 0x80000000u)
    {
        u32 largeIndex = packedOffset & 0x7fffffffu;
        u64 largePos   = largeTable + (u64)largeIndex * 8;

        if(largePos > trailerStart || trailerStart - largePos < 8)
        {
            GF_ERROR("IDX large-offset entry is out of bounds.");
            return false;
        }

        u64 largeOffset = 0;
        for(u08 i = 0; i < 8; ++i)
        {
            largeOffset |= (u64)idxFile.data[largePos + i] << (8 * (7 - i));
        }

        *offset = largeOffset;
    }
    else
    {
        *offset = packedOffset;
    }

    return true;
}

f_internal bool findObjectInSinglePackfile
(
    gfRepository *repo,
    BinBuffer    hash,
    u64          *offset
){
    if(!repo->singlePackfile.data)
    {
        char packBuf[GF_MAX_PATH];

        StringView gitPACK = pdCstrSV("/.git/objects/pack/");
        gitPACK = pdSVConcat(repo->path, gitPACK, packBuf);

        char *listBuf = calloc(512 + GF_MAX_PATH, 1);
        StringView files     = pdListFiles(gitPACK, listBuf);
        u32        fileCount = pdSVCountByDelim(files, ';');

        if(!fileCount)
        {
            GF_ERROR("found no files in .git/objects/pack folder.");
            return false;
        }

        StringView fileList[fileCount];
        pdSVSeparateByDelim(files, fileList, ';', fileCount);

        for(u08 i = 0; i < fileCount; ++i)
        {
            if(pdSVFind(packIdent, fileList[i]))
            {
                GF_TRACE("repo->listBuf[i]: "PRI_SV, ARG_SV(fileList[i]));

                char fullPackPath[GF_MAX_PATH];
                char fullIdxPath[GF_MAX_PATH];

                StringView tmp = pdSVConcat(gitPACK, fileList[i], fullPackPath);
                pdSVTrim(&tmp, 5, SV_RIGHT);

                pdSVConcat(tmp, idxIdent, fullIdxPath);

                repo->singlePackfile = pdBBReadFile(fullPackPath);
                if(!repo->singlePackfile.data)
                {
                    GF_ERROR("failed to open pack file: '%s'", fullPackPath);
                    return false;
                }

                repo->singleIdxfile = pdBBReadFile(fullIdxPath);
                if(!repo->singleIdxfile.data)
                {
                    GF_ERROR("failed to open idx file: '%s'", fullIdxPath);
                    return false;
                }
            }
        }
    }

    u64 foundOffset = 0;

    if(!findObjectInIDX(repo->singleIdxfile, hash, &foundOffset))
    {
        return false;
    }

    *offset = foundOffset;

    return true;
}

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

    BinBuffer hashCopy = pdBBCpy(hash);

    gfFreeCommit(commit);

    u32 packID = 0;
    u64 offset = 0;

    gfPackInfo outInfo = {0};

    gfRecurseInfo info = {0};
    info.repo       = repo;
    info.hash       = hashCopy;
    info.index      = &offset;
    info.outInfo    = &outInfo;
    info.firstCall  = true;

    if(findObjectInMIDX(repo, hashCopy, &packID, &offset))
    {
        GF_TRACE("found object in MIDX.");
        info.packFileID = packID;

        if(!resolveObjRecurse(&info))
        {
            GF_ERROR("failed to resolve commit recursively.");
            return false;
        }

        GF_ASSERT(outInfo.type == GF_OBJ_COMMIT, "resolved a non-commit object.");

        return readCommitFromPtr(outInfo.data, commit, hashCopy, outInfo.size);
    }

    if(readCommitFromDisk(repo, hashCopy, commit))
    {
        GF_TRACE("found object as loose file on disk.");
        return true;
    }

    if(findObjectInSinglePackfile(repo, hashCopy, &offset))
    {
        GF_TRACE("found object in packfile, outside of MIDX.");
        info.fallbackPackfile = repo->singlePackfile;

        if(!resolveObjRecurse(&info))
        {
            GF_ERROR("failed to resolve commit recursively.");
            return false;
        }

        GF_ASSERT(outInfo.type == GF_OBJ_COMMIT, "resolved a non-commit object.");

        readCommitFromPtr(outInfo.data, commit, hashCopy, outInfo.size);

        return true;
    }

    char textualBuf[repo->oidSize * 2];

    StringView textualHash;
    textualHash.data = textualBuf;
    textualHash.size = repo->oidSize * 2;

    gfValueToHexString(hashCopy.data, repo->oidSize, textualBuf);
    GF_ERROR("could not find commit with hash '"PRI_SV"' anywhere.",
            ARG_SV(textualHash));
    return false;
}

bool gfRevwalkNext
(
    gfRepository       *repo,
    gfCommitInfo       *commit,
    pdStack(BinBuffer) *pending,
    pdStack(BinBuffer) *visited
){
    if(commit->parentHashes)
    {
        while(pdStackSize(commit->parentHashes))
        {
            BinBuffer parent = {0};
            pdStackPop(commit->parentHashes, parent);
            pdStackPush((*pending), parent);

            #ifdef GF_PRI_TRACE
                char hashBuf[commit->hash.size * 2];
                StringView numParent = {0};
                numParent.data = hashBuf;
                numParent.size = commit->hash.size * 2;
                gfValueToHexString(parent.data, (u08)commit->hash.size, hashBuf);

                GF_TRACE("added parent '"PRI_SV"' to pending.", ARG_SV(numParent));
            #endif
        }
    }

    if(!(*pending) || !pdStackSize((*pending)))
    {
        GF_TRACE("end gfRevwalk: no parents, nothing pending.");
        return false;
    }

    BinBuffer nextHash  = {0};
    u08       firstByte = 0;
    bool      foundNew  = false;

    while(pdStackSize(*pending))
    {
        pdStackPop((*pending), nextHash);
        firstByte = nextHash.data[0];
        bool seen = false;

        if(visited[firstByte])
        {
            for(size i = 0; i < pdArrSize(visited[firstByte]); ++i)
            {
                if(!memcmp(visited[firstByte][i].data, nextHash.data, nextHash.size))
                {
                    GF_TRACE("skipping visited commit.");
                    seen = true;
                    break;
                }
            }
        }

        if(seen)
        {
            continue;
        }

        foundNew = true;
        break;
    }

    if(!foundNew)
    {
        GF_TRACE("end gfRevwalk: no new commits in pending.");
        return false;
    }

    #ifdef GF_PRI_TRACE
        char hashBuf[commit->hash.size * 2];
        StringView numNext = {0};
        numNext.data = hashBuf;
        numNext.size = commit->hash.size * 2;
        gfValueToHexString(nextHash.data, (u08)commit->hash.size, hashBuf);

        GF_TRACE("picked up '"PRI_SV"' from pending.", ARG_SV(numNext));
    #endif

    pdArrPush(visited[firstByte], nextHash);
    return gfReadObjectByHash(repo, nextHash, commit);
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
    repo->path  = pdSVCpy(absolute);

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

    repo->oidSize = 20;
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

    size cacheCount = 1;

    if(repo->packFiles && pdArrSize(repo->packFiles))
    {
        cacheCount = pdArrSize(repo->packFiles);
    }

    gfCache *caches = calloc(cacheCount, sizeof(gfCache));
    repo->caches = caches;

    for(size i = 0; i < cacheCount; ++i)
    {
        repo->caches[i].objects = calloc(256, sizeof(gfPackInfo*));
    }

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

        if(!gfReadObjectByHash(repo, hash, head))
        {
            GF_ERROR("failed to resolve HEAD commit.");
        }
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
                GF_ERROR("failed to read HEAD file: '%s'", headBuf);
                return;
            }

            gfHexStringToValue(headFile.data, repo->oidSize, hashBuf);
            GF_TRACE("identified HEAD from ref: '"PRI_SV"'", ARG_SV(headFile));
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

            u64  index = 0;
            bool found = false;
            while(index < headFile.size)
            {
                pdSVReadLine(headFile, &index, &line, GF_MAX_PATH);
                StringView path = pdCstrSV(lineBuf + repo->oidSize * 2 + 1);

                if(pdSVSame(path, headPackedIdent))
                {
                    gfHexStringToValue(lineBuf, repo->oidSize, hashBuf);
                    GF_TRACE("identified HEAD: '"PRI_SV"'", ARG_SV(line));
                    found = true;
                    break;
                }
            }

            if(!found)
            {
                GF_ERROR("couldn't actually find packed ref HEAD.");
                return;
            }
        }

        hash.data = hashBuf;
        hash.size = repo->oidSize;

        if(!gfReadObjectByHash(repo, hash, head))
        {
            GF_ERROR("failed to resolve HEAD commit.");
        }
        pdSVFree(&headFile);
    }

    GF_ASSERT(head->hash.data && head->hash.size, "did not set HEAD hash correctly.");

    pdSVFree(&configFile);
    pdSVFree(&toFree);
}
