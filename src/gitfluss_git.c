#include "gitfluss.h"
#include "gf_print_macros.h"

#include "datasurf_main.h"

#include "pd_path.h"
#include "pd_util.h"
#include "pd_dyn_arr.h"

#include <inttypes.h>
#include <memory.h>

#define TEN_MILLION 10000000

s_global const char *magicMIDX = "MIDX";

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
s_global const StringView authorIdent     = { .size = 6,  .data = "author"            };
s_global const StringView parentIdent     = { .size = 6,  .data = "parent"            };
s_global const StringView sha256Ident     = { .size = 6,  .data = "sha256"            };
s_global const StringView committerIdent  = { .size = 9,  .data = "committer"         };
s_global const StringView objFormatIdent  = { .size = 14, .data = "objectFormat ="    };
s_global const StringView gitObjectFolder = { .size = 14, .data = "/.git/objects/"    };
s_global const StringView headPackedIdent = { .size = 15, .data = "refs/heads/main"   };
s_global const StringView packedHeadIdent = { .size = 17, .data = "/.git/packed-refs" };

s_global const char hexValues[] = "0123456789abcdef";

f_internal void gfValueToHex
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

    pdSVFree(&commit->hash);
    pdSVFree(&commit->summary);

    if(commit->parentHashes)
    {
        for(u16 i = 0; i < pdArrSize(commit->parentHashes); ++i)
        {
            pdSVFree(&commit->parentHashes[i]);
        }
        pdArrFree(commit->parentHashes);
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
    StringView   hash,
    u64          bufsize
){
    GF_ASSERT(commitBuf, "passed nullptr buffer to readCommitFromPtr.");
    GF_ASSERT(commit,    "passed nullptr commit to readCommitFromPtr.");
    GF_ASSERT(hash.data, "passed nullptr hash data to readCommitFromPtr.");

    commit->hash = hash;

    char lineBuf[1024] = {0};
    String line = {0};
    line.data = lineBuf;

    StringView commitBufSV = {0};
    commitBufSV.data = (char*)commitBuf;
    commitBufSV.size = bufsize;

    pdArrReserve(commit->parentHashes, 2);

    u64 index = 0;
    while(pdSVReadLine(commitBufSV, &index, &line, 1024))
    {
        if(pdSVFind(parentIdent, *((StringView*)&line)) == line.data)
        {
            line.data += parentIdent.size + 1;
            line.size -= parentIdent.size + 1;

            pdArrPush(commit->parentHashes, pdSVCpy(*((StringView*)&line)));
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

f_internal void readCommitFromFile
(
    StringView   path,
    StringView   hash,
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

    readCommitFromPtr(dstBuf, commit, pdSVCpy(hash), GF_BUFSIZE * 4);
    free(dstBuf);
    free(commitFile.data);
}

f_internal bool resolveObjOnDisk
(
    gfRecurseInfo *info
){
    StringView hashStart = info->hash;
    hashStart.size = 2;

    StringView hashRest = info->hash;
    pdSVTrim(&hashRest, 2, SV_LEFT);

    char pathBuf[GF_MAX_PATH];

    StringView objPath = pdSVConcat(info->repository, gitObjectFolder, pathBuf);
    objPath = pdSVConcat(objPath, hashStart, pathBuf);
    objPath = pdSVConcat(objPath, sep, pathBuf);
    objPath = pdSVConcat(objPath, hashRest, pathBuf);

    char objPathBuf[objPath.size + 1];
    pdSVCstr(objPath, pathBuf);

    u08 result = pdVerifyPath(objPath);
    if(result == PD_TYPE_FILE)
    {
        GF_TRACE("opening to read object from path: '"PRI_SV"'", ARG_SV(objPath));

        BinBuffer zlibBuf = pdReadBinFile(objPathBuf);

        // TODO: resolve object rest of the way here and add the resolved
        // object to the cache!!

        //
        printf("-Wunused on buffer: %p\n", zlibBuf.data);
        GF_WARN("reading generic object from loose file unimplemented.");
        return false;
        //

        GF_TRACE("reading object from loose file.");
        return true;
    }

    return false;
}

f_internal inline bool readIDXFanout
(
    u08 *idxFile,
    u64 *index,
    u32 *fanouts
){
    for(u16 i = 0; i < 256; ++i)
    {
        for(u08 j = 0; j < 4; ++j)
        {
            fanouts[i] |= (u32)(idxFile[(*index)++] << (8 * (3 - j)));
        }
    }

    return true;
}

f_internal gfObjectOffset *readIDXV1
(
    u08 *idxFile,
    u64 *index,
    u08 oidSize,
    u64 packFileSize
){
    u32            fanout[256] = {0};
    gfObjectOffset *objof      = 0;

    //
    GF_WARN("TODO: .idx V1 files unhandled.");
    // -Wunused
    printf("-Wunused: hash size: %u\n", oidSize * 2);
    return 0;
    //

    if(!readIDXFanout(idxFile, index, fanout))
    {
        GF_ERROR("could not read fanouts of v1 IDX file.");
        return 0;
    }

    for(u32 i = 0; i < fanout[255]; ++i)
    {
        u32 offset = 0;
        for(u08 j = 0; j < 4; ++j)
        {
            offset |= (u32)(idxFile[(*index)++] << (8 * (3 - j)));
        }

        if(offset >= packFileSize)
        {
            GF_ERROR("pack offset is out of bounds.");
            return 0;
        }
    }

    return objof;
}

f_internal gfObjectOffset *readIDXV2
(
    u08 *idxFile,
    u64 *index,
    u08 oidSize,
    u64 packFileSize
){
    gfObjectOffset *objof = 0;

    pdArrReserve(objof, 1024);

    u32 version = 0;
    for(u08 j = 0; j < 4; ++j)
    {
        version |= (u32)idxFile[(*index)++] << (3 - j) * 8;
    }

    if(version != 2)
    {
        GF_ERROR("unknown IDX v2 version number: %"PRIu32, version);
        return objof;
    }

    u32 fanout[256] = {0};
    if(!readIDXFanout(idxFile, index, fanout))
    {
        GF_ERROR("could not read fanouts of v2 IDX file.");
        return objof;
    }

    pdArrReserve(objof, fanout[255]);

    for(u32 i = 0; i < fanout[255]; ++i)
    {
        char nameBuf[oidSize * 2];
        gfValueToHex(&idxFile[*index], oidSize, nameBuf);
        *index += oidSize;

        StringView name;
        name.data = nameBuf;
        name.size = oidSize * 2;

        gfObjectOffset oo;
        oo.hash = pdSVCpy(name);
        pdArrPush(objof, oo);
        // GF_TRACE("pushed object with hash '"PRI_SV"' to object-offset table.",
        //          ARG_SV(oo.hash));
    }

    *index += fanout[255] * 4;

    for(u32 i = 0; i < fanout[255]; ++i)
    {
        u32 offset = 0;
        for(u08 j = 0; j < 4; ++j)
        {
            offset |= (u32)idxFile[(*index)++] << (3 - j) * 8;
        }

        if(offset & 0x80000000)
        {
            offset &= 0x7FFFFFFF;
            // TODO: do something with these
            GF_WARN("object offset via index into large offset table unhandled: %"
                    PRIu32, offset);
            continue;
        }

        if(offset >= packFileSize)
        {
            GF_ERROR("invalid pack offset %"PRIu32" for filesize %"PRIu64,
                     offset, packFileSize);
            pdArrFree(objof);
            return objof;
        }

        objof[i].offset = offset;
    }

    return objof;
}

// this function is not very good, but I can't really be bothered right now to make it
// not suck. reading the MIDX would be an improvement.
f_internal gfHashLocation findObjectOffset
(
    StringView objectsPath,
    StringView hash
){
    gfHashLocation loc = {0};

    char packBuf[GF_MAX_PATH];
    StringView pack = pdCstrSV("/pack/");

    pack = pdSVConcat(objectsPath, pack, packBuf);

    char       listBuf[GF_MAX_PATH * 2];
    StringView list          = pdListFiles(pack, listBuf);
    u64        fileCount     = pdSVCountByDelim(list, ';');

    StringView fileBuf[fileCount];
    for(u64 i = 0; i < fileCount; ++i)
    {
        fileBuf[i].data = 0;
        fileBuf[i].size = 0;
    }

    pdSVSeparateByDelim(list, fileBuf, ';', fileCount);

    for(u64 f = 0; f < fileCount; ++f)
    {
        if(pdSVFind(idxIdent, fileBuf[f]))
        {
            char tmpBuf[GF_MAX_PATH];
            StringView idxPath = pdSVConcat(pack, fileBuf[f], tmpBuf);

            BinBuffer idxFileBuf = pdReadBinFile(tmpBuf);
            if(!idxFileBuf.data)
            {
                GF_ERROR("failed to open idxFile from findObjectOffset.");
                return (gfHashLocation){0};
            }

            bool v2   = true;
            for(u08 i = 0; i < 4; ++i)
            {
                if((char)idxFileBuf.data[i] != idxV2Magic.data[i])
                {
                    v2 = false;
                }
            }

            u64 index = 4;
            u32 foundIndex = U32MAX;

            if(v2)
            {
                u32 version = 0;
                for(u08 i = 0; i < 4; ++i)
                {
                    version |= (u32)idxFileBuf.data[index++] << ((3 - i) * 8);
                }

                if(version != 2)
                {
                    GF_ERROR("unknown IDX v2 version number: %"PRIu32, version);
                    return (gfHashLocation){0};
                }

                u32 fanout[256] = {0};
                if(!readIDXFanout(idxFileBuf.data, &index, fanout))
                {
                    GF_ERROR("could not read fanouts of v2 IDX file.");
                    return (gfHashLocation){0};
                }

                for(u32 i = 0; i < fanout[255]; ++i)
                {
                    char nameBuf[hash.size];
                    gfValueToHex(&idxFileBuf.data[index], (u08)(hash.size / 2),
                                 nameBuf);
                    index += (u08)hash.size / 2;

                    StringView name = {0};
                    name.data = nameBuf;
                    name.size = hash.size;

                    if(pdSVSame(hash, name))
                    {
                        GF_TRACE("FOUND OBJECT '"PRI_SV"' IN FILE '"PRI_SV
                                 "' AT INDEX %"PRIu32,
                                 ARG_SV(hash), ARG_SV(idxPath), i);
                        foundIndex = i;
                        break;
                    }
                }

                u64 offsetTablePos = 8 + 256 * 4 + fanout[255] * hash.size / 2 +
                                     fanout[255] * 4;
                u64 entryPos = offsetTablePos + (u64)foundIndex * 4;

                index = entryPos;
                // if(fseek(idxFile, (long)entryPos, SEEK_SET) != 0)
                // {
                //     GF_ERROR("could not seek to object offset.");
                //     fclose(idxFile);
                //     return (gfHashLocation){0};
                // }

                u32 offset = 0;
                for(u08 j = 0; j < 4; ++j)
                {
                    offset |= (u32)(idxFileBuf.data[index++] << (8 * (3 - j)));
                }

                if(offset & 0x80000000)
                {
                    offset &= 0x7FFFFFFF;
                    // TODO: do something with these
                    GF_WARN("object offset via index into large offset table unhandled:"
                            " %" PRIu32, offset);
                    return (gfHashLocation){0};
                }

                char packFileBuf[idxPath.size + 2];
                packFileBuf[idxPath.size + 1] = '\0';

                pdSVTrim(&idxPath, 3, SV_RIGHT);
                pdSVConcat(idxPath, pdCstrSV("pack"), packFileBuf);

                StringView packFile = pdCstrSV(packFileBuf);

                loc.index        = offset;
                loc.packFilePath = pdSVCpy(packFile);
            }
            else
            {
                //
                GF_ERROR("IDX v1 from findObjectOffset unhandled.");
                //
            }

            free(idxFileBuf.data);
            return loc;
        }
    }

    return (gfHashLocation){0};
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

f_internal bool resolveObjRecurse
(
    gfRecurseInfo *info
){
    u64        entryStart = *info->index;
    gfPackInfo **cache    = info->cache;
    u08        *packFile  = info->packFile;
    u64        *index     = info->index;
    u08        oidSize    = info->oidSize;
    u64        fileSize   = info->fileSize;
    gfPackInfo *outInfo   = info->outInfo;

    GF_ASSERT(cache, "no cache present, cannot resolve recursively.");

    outInfo->offset = entryStart;

    u08        lastTwo = entryStart & 0xFF;
    gfPackInfo *arr    = cache[lastTwo];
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
        if(resolveObjOnDisk(info))
        {
            return true;
        }

        gfHashLocation result = findObjectOffset(info->repository, info->hash);

        char packFileBuf[result.packFilePath.size + 1];
        pdSVCstr(result.packFilePath, packFileBuf);

        BinBuffer packFileRead = pdReadBinFile(packFileBuf);
        if(!packFileRead.data)
        {
            GF_ERROR("failed to open packfile: '%s'", packFileBuf);
            return false;
        }
        pdSVFree(&result.packFilePath);

        u08        *savedPackFile = info->packFile;
        u64         savedFileSize = info->fileSize;
        u64        *savedIndex    = info->index;
        StringView  savedHash     = info->hash;

        info->packFile = packFileRead.data;
        info->fileSize = packFileRead.size;
        info->index    = &result.index;

        bool success = resolveObjRecurse(info);

        info->packFile = savedPackFile;
        info->fileSize = savedFileSize;
        info->index    = savedIndex;
        info->hash     = savedHash;

        free(packFileRead.data);
        return success;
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

        u64 indexRec  = (entryStart - offset);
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

        char nameBuf[oidSize * 2];
        gfValueToHex(&packFile[*index], oidSize, nameBuf);
        *index += oidSize;

        StringView name = {0};
        name.data = nameBuf;
        name.size = oidSize * 2;

        u64 deltaSize = outInfo->size;

        GF_TRACE("read REF_DELTA object '"PRI_SV"' of size: %"PRIu64,
                 ARG_SV(name), outInfo->size);

        u64 noIndex   = U64MAX;
        info->firstCall = false;
        info->index     = &noIndex;
        info->hash      = name;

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
        GF_TRACE("CACHING OBJECT (REF_DELTA) FOR OFFSET: U64MAX");

        pdArrPush(cache[U64MAX & 0xFF], *outInfo);
        return true;
    }

    return false;
}

f_internal void readCommitsFromOffsets
(
    StringView     path,
    gfObjectOffset *objof,
    gfPackInfo     **cache,
    gfCommitInfo   **table,
    gfThreadLock   *tableLocks,
    u08            oidSize
){
    char pathCstr[path.size + 1];
    pdSVCstr(path, pathCstr);
    path.data = pathCstr;

    GF_TRACE("opening packFile: '"PRI_SV"'...", ARG_SV(path));
    BinBuffer packFile = pdReadBinFile(path.data);
    if(!packFile.data)
    {
        GF_WARN("couldn't open pack file: '"PRI_SV"'", ARG_SV(path));
        return;
    }

    StringView repository = path;
    size trimCount = path.size - ((size)(pdSVFind(gitObjectFolder, path) - path.data) +
                                  gitObjectFolder.size);
    pdSVTrim(&repository, trimCount, SV_RIGHT);

    gfRecurseInfo info = {0};
    info.repository = repository;
    info.packFile   = packFile.data;
    info.fileSize   = packFile.size;
    info.cache      = cache;
    info.oidSize    = oidSize;

    u64 arraySize = pdArrSize(objof);

    GF_ASSERT(arraySize < U32MAX, "arraySize >= U32MAX!");
    GF_TRACE("reading %"PRIu64" objects from offsets into packfile.", arraySize);

    for(u64 i = 0; i < arraySize; ++i)
    {
        gfPackInfo outInfo = {0};
        u64        index   = objof[i].offset;

        info.hash      = objof[i].hash;
        info.index     = &index;
        info.outInfo   = &outInfo;
        info.firstCall = true;

        GF_TRACE("resolving '"PRI_SV"' at offset %"PRIu32" from "
                 "readCommitsFromOffsets...", ARG_SV(objof[i].hash), objof[i].offset);

        if(!resolveObjRecurse(&info))
        {
            GF_ERROR("could not resolve '"PRI_SV"' recursively.",
                     ARG_SV(objof[i].hash));
            free(packFile.data);
            return;
        }

        if(outInfo.type != GF_OBJ_COMMIT)
        {
            GF_TRACE("'"PRI_SV"' is not a commit, but of type: %"PRIu8". skipping...",
                     ARG_SV(objof[i].hash), outInfo.type);
            continue;
        }

        GF_TRACE("resolved '"PRI_SV"' from readCommitsFromOffsets.",
                 ARG_SV(objof[i].hash));

        gfCommitInfo commit = {0};
        StringView   hash   = pdSVCpy(objof[i].hash);

        gfFreeCommit(&commit);
        readCommitFromPtr(outInfo.data, &commit, hash, outInfo.size);

        u08 firstTwo = gfTwoCharsToByte(hash.data[0], hash.data[1]);
        gfLock(&tableLocks[firstTwo]);
        pdArrPush(table[firstTwo], commit);
        gfUnlock(&tableLocks[firstTwo]);
    }

    for(u16 i = 0; i < 256; ++i)
    {
        if(!cache[i])
        {
            continue;
        }

        u64 arrSize = pdArrSize(cache[i]);
        for(u64 j = 0; j < arrSize; ++j)
        {
            if(cache[i][j].data)
            {
                free(cache[i][j].data);
            }
        }

        pdArrFree(cache[i]);
    }

    free(packFile.data);
}

f_internal void threadReadPackfile
(
    void *args
){
    gfPackedThreadData *data = (gfPackedThreadData*)args;

    StringView   idxPath     = data->idxPath;
    gfCommitInfo **table     = data->table;
    gfThreadLock *tableLocks = data->tableLocks;
    u08          oidSize     = data->oidSize;

    BinBuffer idxFileBuf = pdReadBinFile(idxPath.data);
    if(!idxFileBuf.data)
    {
        GF_ERROR("could not open .idx file: '"PRI_SV"'", ARG_SV(idxPath));
        return;
    }

    bool v2 = true;
    for(u08 i = 0; i < 4; ++i)
    {
        if((char)idxFileBuf.data[i] != idxV2Magic.data[i])
        {
            v2 = false;
            break;
        }
    }

    u64 index = 4;

    char packBuf[GF_MAX_PATH];
    idxPath.size -= 4;
    StringView packPath = pdSVConcat(idxPath, pdCstrSV(".pack"), packBuf);
    idxPath.size += 4;

    u64 packFileSize = 0;

    FILE *packFile = fopen(packPath.data, "rb");
    if(!packFile)
    {
        GF_ERROR("could not open packfile from path '%s'.", packPath.data);
        return;
    }
    else
    {
        fseek(packFile, 0, SEEK_END);
        packFileSize = (u64)ftell(packFile);
    }

    gfObjectOffset *objof = 0;

    if(v2)
    {
        GF_TRACE("reading .idx v2 file: '"PRI_SV"'", ARG_SV(idxPath));
        objof = readIDXV2(idxFileBuf.data, &index, oidSize, packFileSize);
    }
    else
    {
        GF_TRACE("reading .idx v1 file: '"PRI_SV"'", ARG_SV(idxPath));
        index = 0;
        objof = readIDXV1(idxFileBuf.data, &index, oidSize, packFileSize);
    }

    gfPackInfo *cache[256] = {0};
    readCommitsFromOffsets(packPath, objof, cache, table, tableLocks, oidSize);

    u64 arraySize = pdArrSize(objof);
    for(u64 i = 0; i < arraySize; ++i)
    {
        pdSVFree(&objof[i].hash);
    }
    pdArrFree(objof);

    free(idxFileBuf.data);
    fclose(packFile);
}

f_internal void readMIDXFile
(
    gfRepository *repo,
    StringView   hash,
    BinBuffer    midxFile,
    gfCommitInfo **commitTable,
    u08          firstTwo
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

    u08 version = midxFile.data[index++];
    u08 objID   = midxFile.data[index++];

    if(objID == 1 && hash.size != 40)
    {
        GF_ERROR("objID mismatch (SHA-1) with hash length (%"PRIu64")", hash.size);
        return;
    }
    else if(objID == 2 && hash.size != 64)
    {
        GF_ERROR("objID mismatch (SHA-256) with hash length (%"PRIu64")", hash.size);
        return;
    }

    u08 numChunks = midxFile.data[index++];
    u08 midxCount = midxFile.data[index++];

    GF_ASSERT(midxCount == 0, "expected 0.");

    StringView *idxFiles = 0;
    pdArrReserve(idxFiles, 2);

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

                pdArrPush(idxFiles, filename);
                GF_TRACE("found idx: '"PRI_SV"'", ARG_SV(filename));
                offset += filename.size + 1;
            }
            repo->idxFileNames = idxFiles;

            pdArrReserve(repo->packFiles, pdArrSize(idxFiles));

            char dirBuf[GF_MAX_PATH];
            pdSVCstr(repo->path, dirBuf);

            StringView directory;
            directory.data = dirBuf;
            directory.size = repo->path.size;

            for(size j = 0; j < pdArrSize(idxFiles); ++j)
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

                tmp = pdSVConcat(tmp, idxFiles[j], packBuf);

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

    repo->flags &= GF_FLAG_MIDX_FILE;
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

// PERF: i mean, this works, but if we don't make a more tailored resolveobjrecurse,
// it's gonna stay real, real bad.
f_internal bool resolveFromMIDX
(
    gfRepository *repo,
    StringView   hash,
    gfCommitInfo *commit,
    gfCommitInfo **commitTable,
    u08          firstTwo
){
    GF_ASSERT(repo->midxFile.data && repo->midxFile.size, "repo->midxFile is NULL.");
    GF_ASSERT(hash.data && hash.size, "hash is NULL.");

    u08 *oidfData = repo->midxFile.data + repo->midxOIDF;
    u08 *oidlData = repo->midxFile.data + repo->midxOIDL;
    u08 *ooffData = repo->midxFile.data + repo->midxOOFF;

    u08 numericalHash[repo->oidSize];

    for(u08 i = 0; i < repo->oidSize; ++i)
    {
        numericalHash[i] = gfTwoCharsToByte(hash.data[i * 2], hash.data[i * 2 + 1]);
    }

    u32 lo = 0;
    if(firstTwo)
    {
        u08 index  = 0;
        u08 *start = (oidfData + (firstTwo - 1) * 4);
        for(u08 i = 0; i < 4; ++i)
        {
            lo |= (u32)(start[index++]) << (8 * (3 - i));
        }
    }

    u32 hi     = 0;
    u08 index  = 0;
    u08 *start = oidfData + firstTwo * 4;
    for(u08 i = 0; i < 4; ++i)
    {
        hi |= (u32)(start[index++]) << (8 * (3 - i));
    }

    u32 left  = lo;
    u32 right = hi;

    while(left < right)
    {
        u32 mid    = left + (right - left) / 2;
        u08 *maybe = oidlData + mid * repo->oidSize;
        if(memcmp(maybe, numericalHash, repo->oidSize) < 0)
        {
            left = mid + 1;
        }
        else
        {
            right = mid;
        }
    }

    if(left >= hi)
    {
        GF_ERROR("Couldn't find hash in MIDX.");
        return false;
    }

    u08 *maybe = oidlData + left * repo->oidSize;
    if(memcmp(maybe, numericalHash, repo->oidSize))
    {
        GF_ERROR("Couldn't find hash in MIDX.");
        return false;
    }

    u08 *entry = ooffData + left * 8;

    index = 0;
    u32 objPackId = 0;
    for(u08 i = 0; i < 4; ++i)
    {
        objPackId |= (u32)entry[index++] << (8 * (3 - i));
    }

    u32 objOffset = 0;
    for(u08 i = 0; i < 4; ++i)
    {
        objOffset |= (u32)entry[index++] << (8 * (3 - i));
    }

    if(objOffset & 0x80000000)
    {
        GF_WARN("large offsets unhandled.");
        return false;
    }
    else
    {
        gfPackInfo *cache[256] = {0};
        gfPackInfo outInfo     = {0};
        u64        indexRec    = objOffset;

        gfRecurseInfo info = {0};
        info.repository = repo->path;
        info.packFile   = repo->packFiles[objPackId].data;
        info.fileSize   = repo->packFiles[objPackId].size;
        info.cache      = cache;
        info.oidSize    = repo->oidSize;
        info.hash       = hash;
        info.index      = &indexRec;
        info.outInfo    = &outInfo;
        info.firstCall  = true;

        if(!resolveObjRecurse(&info))
        {
            GF_ERROR("could not resolve '"PRI_SV"' recursively.", ARG_SV(hash));
            return false;
        }

        GF_ASSERT(outInfo.type == GF_OBJ_COMMIT, "shouldn't ever resolve a non-commit "
                  "object from here.");

        GF_TRACE("resolved '"PRI_SV"' from resolveFromMIDX.", ARG_SV(hash));

        StringView cpyHash = pdSVCpy(hash);

        gfCommitInfo tmp = {0};

        gfFreeCommit(commit);
        readCommitFromPtr(outInfo.data, &tmp, cpyHash, outInfo.size);

        pdArrPush(commitTable[firstTwo], tmp);

        commit->hash          = pdSVCpy(tmp.hash);
        commit->summary       = pdSVCpy(tmp.summary);
        commit->authorName    = pdSVCpy(tmp.authorName);
        commit->authorMail    = pdSVCpy(tmp.authorMail);
        commit->committerName = pdSVCpy(tmp.committerName);
        commit->committerMail = pdSVCpy(tmp.committerMail);
        commit->authorTime    = tmp.authorTime;
        commit->committerTime = tmp.committerTime;

        if(tmp.parentHashes)
        {
            for(u64 j = 0; j < pdArrSize(tmp.parentHashes); ++j)
            {
                pdArrPush(commit->parentHashes, pdSVCpy(tmp.parentHashes[j]));
            }
        }
    }

    return true;
}

f_internal bool resolveFromPackfiles
(
    gfRepository *repo,
    StringView   hash,
    gfCommitInfo *commit,
    gfCommitInfo **commitTable,
    u08          firstTwo
){
    GF_ASSERT(commitTable, "cannot work with a nullptr commitTable.");

    if(repo->flags & GF_FLAG_MIDX_FILE)
    {
        return resolveFromMIDX(repo, hash, commit, commitTable, firstTwo);
    }
    else if(repo->flags & GF_FLAG_MIDX_DIR)
    {
        readMIDXDir();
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
            return false;
        }

        readMIDXFile(repo, hash, midxFile, commitTable, firstTwo);
        repo->midxFile = midxFile;
        return resolveFromMIDX(repo, hash, commit, commitTable, firstTwo);
    }
    else if(pdVerifyPath(midxD) == PD_TYPE_DIRECTORY)
    {
        readMIDXDir();
    }

    GF_TRACE("fallback to reading all packfiles manually.");

    if(!repo->fileCount)
    {
        GF_TRACE("found no files in .git/objects/pack folder.");
        return false;
    }
    GF_TRACE("found %"PRIu32" files in .git/objects/pack folder.", repo->fileCount);

    StringView fileBuf[repo->fileCount];
    for(u32 i = 0; i < repo->fileCount; ++i)
    {
        fileBuf[i].data = 0;
        fileBuf[i].size = 0;
    }

    gfThread threads[repo->fileCount];
    gfPackedThreadData threadData[repo->fileCount];
    gfThreadLock tableLocks[256] = {0};
    char tmpBufs[repo->fileCount * GF_MAX_PATH];

    #ifdef BUILD_WINDOWS
        for(u16 i = 0; i < 256; ++i)
        {
            InitializeSRWLock(&tableLocks[i]);
        }
    #endif

    char packBuf[GF_MAX_PATH];
    StringView packIdent = pdCstrSV("/.git/objects/pack/");
    StringView gitPACK   = pdSVConcat(repo->path, packIdent, packBuf);

    bool dispatched[repo->fileCount];

    pdSVSeparateByDelim(repo->fileList, fileBuf, ';', repo->fileCount);
    for(u32 i = 0; i < repo->fileCount; ++i)
    {
        if(pdSVFind(idxIdent, fileBuf[i]))
        {
            StringView idxPath = pdSVConcat(gitPACK, fileBuf[i],
                                            &tmpBufs[i * GF_MAX_PATH]);
            threadData[i].id         = i + repo->repoCount;
            threadData[i].idxPath    = idxPath;
            threadData[i].table      = commitTable;
            threadData[i].tableLocks = tableLocks;
            threadData[i].oidSize    = repo->oidSize;

            GF_TRACE("dispatching thread #%"PRIu32".", i);
            gfDispatchThread(&threads[i], (void*)threadReadPackfile, &threadData[i]);
            dispatched[i] = true;
        }
        else
        {
            dispatched[i] = false;
        }
    }

    for(u32 i = 0; i < repo->fileCount; ++i)
    {
        if(!dispatched[i])
        {
            continue;
        }

        GF_TRACE("waiting on thread #%u", i);
        gfWaitThread(threads[i]);
    }

    if(!commitTable[firstTwo])
    {
        return false;
    }

    for(u64 i = 0; i < pdArrSize(commitTable[firstTwo]); ++i)
    {
        gfCommitInfo tmp = commitTable[firstTwo][i];
        if(pdSVSame(hash, tmp.hash))
        {
            commit->hash          = pdSVCpy(tmp.hash);
            commit->summary       = pdSVCpy(tmp.summary);
            commit->authorName    = pdSVCpy(tmp.authorName);
            commit->authorMail    = pdSVCpy(tmp.authorMail);
            commit->committerName = pdSVCpy(tmp.committerName);
            commit->committerMail = pdSVCpy(tmp.committerMail);
            commit->authorTime    = tmp.authorTime;
            commit->committerTime = tmp.committerTime;

            if(tmp.parentHashes)
            {
                for(u64 j = 0; j < pdArrSize(tmp.parentHashes); ++j)
                {
                    pdArrPush(commit->parentHashes, pdSVCpy(tmp.parentHashes[j]));
                }
            }

            return true;
        }
    }

    return false;
}

bool gfGetCommitInfo
(
    gfRepository *repo,
    StringView   hash,
    gfCommitInfo *commit,
    gfCommitInfo **commitTable
){
    if(!commit)
    {
        GF_ERROR("commit that was passed is nullptr.");
        return false;
    }
    if(!commitTable)
    {
        GF_ERROR("cache does not exist.");
        return false;
    }

    GF_ASSERT(repo->path.data && repo->path.size, "cannot open null repository.");

    GF_ASSERT(hash.size == 40 || hash.size == 64, "commit hash has invalid size: %"
              PRIu64". should be either 40 or 64 characters big. passed hash was: '"
              PRI_SV"'", hash.size, ARG_SV(hash));

    GF_ASSERT(hash.data, "cannot lookup commit with no hash.");

    GF_TRACE("looking for commit with hash: "PRI_SV, ARG_SV(hash));

    // ensure we have a clean slate to work with
    gfFreeCommit(commit);

    StringView hashStart = pdSVCpy(hash);
    hashStart.size = 2;

    StringView hashRest = hash;
    pdSVTrim(&hashRest, 2, SV_LEFT);

    u08 firstTwo = gfTwoCharsToByte(hash.data[0], hash.data[1]);
    if(commitTable[firstTwo])
    {
        u64 arraySize = pdArrSize(commitTable[firstTwo]);
        GF_TRACE("looking for commit in cache[0x%c%c]: size %"PRIu64,
                 hash.data[0], hash.data[1], arraySize);

        for(u64 i = 0; i < arraySize; ++i)
        {
            gfCommitInfo tmp = commitTable[firstTwo][i];

            GF_TRACE("checking against commit in table[0x%x]: "PRI_SV,
                     firstTwo, ARG_SV(tmp.hash));

            if(pdSVSame(hash, tmp.hash))
            {
                commit->hash          = pdSVCpy(tmp.hash);
                commit->summary       = pdSVCpy(tmp.summary);
                commit->authorName    = pdSVCpy(tmp.authorName);
                commit->authorMail    = pdSVCpy(tmp.authorMail);
                commit->committerName = pdSVCpy(tmp.committerName);
                commit->committerMail = pdSVCpy(tmp.committerMail);
                commit->authorTime    = tmp.authorTime;
                commit->committerTime = tmp.committerTime;

                if(tmp.parentHashes)
                {
                    for(u64 j = 0; j < pdArrSize(tmp.parentHashes); ++j)
                    {
                        pdArrPush(commit->parentHashes, pdSVCpy(tmp.parentHashes[j]));
                    }
                }

                GF_TRACE("found commit in cache!");
                pdSVFree(&hashStart);
                return true;
            }
        }
    }

    GF_TRACE("table[0x%x] has no data. looking on disk...", firstTwo);

    char pathBuf[GF_MAX_PATH];
    StringView commitPath = pdSVConcat(repo->path, gitObjectFolder, pathBuf);
    commitPath = pdSVConcat(commitPath, hashStart, pathBuf);
    commitPath = pdSVConcat(commitPath, sep, pathBuf);
    commitPath = pdSVConcat(commitPath, hashRest, pathBuf);

    u08 result = pdVerifyPath(commitPath);
    if(result == PD_TYPE_FILE)
    {
        readCommitFromFile(commitPath, hash, commit);
        pdSVFree(&hashStart);
        return true;
    }

    GF_TRACE("object not found under .git/objects/%"PRIx8"/... looking in packfiles...",
             firstTwo);

    if(!resolveFromPackfiles(repo, hash, commit, commitTable, firstTwo))
    {
        GF_ERROR("could not find commit with hash '"PRI_SV"' anywhere.", ARG_SV(hash));
        pdSVFree(&hashStart);
        return false;
    }

    pdSVFree(&hashStart);
    return true;
}

void gfInitRepository
(
    gfRepository *repo,
    gfCommitInfo *head,
    gfCommitInfo **commitTable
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

    StringView readHead = pdSVReadFile(absoluteBuf);
    StringView toFree = readHead;
    if(!readHead.data)
    {
        GF_WARN("couldn't read HEAD file.");
        pdSVFree(&configFile);
        return;
    }

    const char *refLoc = pdSVFind(refIdent, readHead);
    if(refLoc && !(refLoc == readHead.data))
    {
        GF_TRACE("identified HEAD: '"PRI_SV"'", ARG_SV(readHead));
        gfGetCommitInfo(repo, readHead, head, 0);
        pdSVFree(&configFile);
        pdSVFree(&toFree);
        return;
    }

    readHead.data += 5;
    readHead.size -= 6;
    GF_TRACE("identified HEAD ref: '"PRI_SV"'", ARG_SV(readHead));

    StringView ref = pdCstrSV("/.git/");
    char refBuf[GF_MAX_PATH];
    char headBuf[GF_MAX_PATH];

    ref      = pdSVConcat(ref, readHead, refBuf);
    readHead = pdSVConcat(repo->path, ref, headBuf);

    GF_TRACE("opening ref under '"PRI_SV"'...", ARG_SV(readHead));

    char hashBuf[64] = {0};
    StringView hash  = {0};

    StringView headFile;

    if(pdVerifyPath(readHead))
    {
        headFile = pdSVReadFile(headBuf);
        hash.data = headFile.data;
    }
    else
    {
        char lineBuf[GF_MAX_PATH];
        char packedHeadBuf[GF_MAX_PATH];

        StringView packedHead = pdSVConcat(repo->path, packedHeadIdent, packedHeadBuf);
        headFile = pdSVReadFile(packedHeadBuf);
        if(!headFile.data)
        {
            GF_ERROR("found ref neither under '"PRI_SV"' nor in '"PRI_SV"'.",
                     ARG_SV(readHead), ARG_SV(packedHead));
            return;
        }

        String line = {0};
        line.data = lineBuf;

        u64 index = 0;
        while(index < headFile.size)
        {
            pdSVReadLine(headFile, &index, &line, GF_MAX_PATH);
            StringView path = pdCstrSV(lineBuf + repo->oidSize * 2 + 1);

            if(pdSVSame(path, headPackedIdent))
            {
                for(u08 i = 0; i < repo->oidSize * 2; ++i)
                {
                    hashBuf[i] = lineBuf[i];
                }
                break;
            }
        }
        hash.data = hashBuf;
    }

    hash.size = repo->oidSize * 2;
    GF_TRACE("identified HEAD: '"PRI_SV"'", ARG_SV(hash));
    gfGetCommitInfo(repo, hash, head, commitTable);

    pdSVFree(&configFile);
    pdSVFree(&headFile);
    pdSVFree(&toFree);
}
