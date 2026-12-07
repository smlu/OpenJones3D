#include <unity_fixture.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sith/Cog/sithCog.h>
#include <sith/Cog/sithCogParse.h>
#include <sith/Main/sithMain.h>

#include <std/General/std.h>
#include <std/General/stdConffile.h>
#include <std/General/stdUtil.h>

#include "../../World/Tests/sithThingTestSupport.h"

#define SITHCOGPARSETEST_PATHSIZE 260u

// The COG flex scanner (sithCogFlex.c) is a 7-bit scanner whose yy_ec table has 128 entries
// while YY_CHAR is signed char. A byte >= 0x80 in the code section (e.g. the "ë" in a comment
// of 10_sea_vol_frets.cog) indexed yy_ec out of bounds, which the sanitizer build turns into an
// infinite loop. sithCogFlex_GetCharClass clamps such bytes to the "other character" class 1.
// These tests load a script with a high byte in a code comment and require the same parse
// result as the same script with an ASCII byte.

typedef struct sSithCogParseTestResult
{
    int      bLoaded;
    uint32_t flags;
    size_t   codeSize;
    size_t   numHandlers;
    size_t   numSymbolRefs;
    size_t   numUsedSymbols;
    size_t   tableSize;
} SithCogParseTestResult;

static tHostServices sithCogParseTest_hostServices;
static tHostServices* sithCogParseTest_pPreviousSithHS;
static tHostServices* sithCogParseTest_pPreviousStdHS;
static int sithCogParseTest_scratchSeq;

static int J3DAPI sithCogParseTest_Print(const char* pFormat, ...)
{
    (void)pFormat;
    return 0;
}

static void J3DAPI sithCogParseTest_Assert(const char* pText, const char* pFile, int line)
{
    (void)pFile;
    (void)line;
    TEST_FAIL_MESSAGE(pText);
}

static void* J3DAPI sithCogParseTest_Malloc(size_t size)
{
    return malloc(size ? size : 1u);
}

static void J3DAPI sithCogParseTest_Free(void* pMemory)
{
    free(pMemory);
}

static tFileHandle J3DAPI sithCogParseTest_FileOpen(const char* pFilename, const char* pMode)
{
    FILE* pFile = fopen(pFilename, pMode);
    return (tFileHandle)(uintptr_t)pFile;
}

static int J3DAPI sithCogParseTest_FileClose(tFileHandle fh)
{
    if ( !fh )
    {
        return -1;
    }
    return fclose((FILE*)(uintptr_t)fh);
}

static size_t J3DAPI sithCogParseTest_FileRead(tFileHandle fh, void* pData, size_t size)
{
    return fread(pData, 1u, size, (FILE*)(uintptr_t)fh);
}

static char* J3DAPI sithCogParseTest_FileGets(tFileHandle fh, char* pString, size_t size)
{
    if ( !fh )
    {
        return NULL;
    }
    return fgets(pString, (int)size, (FILE*)(uintptr_t)fh);
}

static void sithCogParseTest_WriteScript(const char* pFilename, const char* pText, size_t size)
{
    FILE* pFile = fopen(pFilename, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(pFile, pFilename);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(size, fwrite(pText, 1u, size, pFile), pFilename);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, fclose(pFile), pFilename);
}

static void sithCogParseTest_RunScript(const char* pFilename, const char* pText, size_t size, SithCogParseTestResult* pOut)
{
    STD_ZEROMEM(pOut, sizeof(*pOut));

    sithCogParseTest_WriteScript(pFilename, pText, size);

    // The parser keeps the symbol and label counters and the syntax tree in file statics;
    // a fresh run must start with no leftovers and a correct lexer restart decision.
    sithCogParse_ResetGlobals();

    SithCogScript script;
    STD_ZEROMEM(&script, sizeof(script));

    // The global COG symbol table (sith_g_pSymbolTable) is only consulted by message handlers
    // and by symbols referenced in the code; the script below uses neither, so sithCog_Startup
    // is intentionally not run here.
    pOut->bLoaded = sithCogParse_Load(pFilename, &script, /*bParseDescription=*/0);

    if ( pOut->bLoaded )
    {
        pOut->flags          = (uint32_t)script.flags;
        pOut->codeSize       = script.codeSize;
        pOut->numHandlers    = script.numHandlers;
        pOut->numSymbolRefs  = script.numSymbolRefs;
        pOut->numUsedSymbols = script.pSymbolTable ? script.pSymbolTable->numUsedSymbols : 0;
        pOut->tableSize      = script.pSymbolTable ? script.pSymbolTable->tableSize : 0;

        sithCog_FreeScriptEntry(&script);
    }

    sithCogParse_ResetGlobals();
    remove(pFilename);
}

static void sithCogParseTest_AssertSameResult(const SithCogParseTestResult* pA, const SithCogParseTestResult* pB)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, pA->bLoaded, "high-byte script failed to load");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, pB->bLoaded, "ascii script failed to load");
    TEST_ASSERT_EQUAL_UINT32(pA->flags, pB->flags);
    TEST_ASSERT_EQUAL_size_t(pA->codeSize, pB->codeSize);
    TEST_ASSERT_EQUAL_size_t(pA->numHandlers, pB->numHandlers);
    TEST_ASSERT_EQUAL_size_t(pA->numSymbolRefs, pB->numSymbolRefs);
    TEST_ASSERT_EQUAL_size_t(pA->numUsedSymbols, pB->numUsedSymbols);
    TEST_ASSERT_EQUAL_size_t(pA->tableSize, pB->tableSize);
}

static void sithCogParseTest_MakeScratchName(char* pPath, size_t pathSize, const char* pTag)
{
    stdUtil_Format(pPath, pathSize, "sithCogParseTest_%s_%d.cog", pTag, sithCogParseTest_scratchSeq++);
    pPath[pathSize - 1u] = '\0';
}

// A script the parser accepts. The empty code section is rejected (statement_list needs at
// least one statement), so the code carries the smallest valid statement, a bare ';'. The
// comment on the code line is the byte that used to index yy_ec out of bounds.
static const char sithCogParseTest_aControlText[] =
    "symbols\n"
    "end\n"
    "code\n"
    "# Volodnikov: \"Meroe, lieutenant...\"\n"
    ";\n"
    "end\n";

TEST_GROUP(sithCogParse);

TEST_SETUP(sithCogParse)
{
    sithCogParseTest_pPreviousSithHS = sith_g_pHS;
    sithCogParseTest_pPreviousStdHS  = std_g_pHS;

    STD_ZEROMEM(&sithCogParseTest_hostServices, sizeof(sithCogParseTest_hostServices));
    sithCogParseTest_hostServices.pStatusPrint  = sithCogParseTest_Print;
    sithCogParseTest_hostServices.pMessagePrint = sithCogParseTest_Print;
    sithCogParseTest_hostServices.pWarningPrint = sithCogParseTest_Print;
    sithCogParseTest_hostServices.pErrorPrint   = sithCogParseTest_Print;
    sithCogParseTest_hostServices.pDebugPrint   = sithCogParseTest_Print;
    sithCogParseTest_hostServices.pAssert       = sithCogParseTest_Assert;
    sithCogParseTest_hostServices.pMalloc       = sithCogParseTest_Malloc;
    sithCogParseTest_hostServices.pFree         = sithCogParseTest_Free;
    sithCogParseTest_hostServices.pFileOpen     = sithCogParseTest_FileOpen;
    sithCogParseTest_hostServices.pFileClose    = sithCogParseTest_FileClose;
    sithCogParseTest_hostServices.pFileRead     = sithCogParseTest_FileRead;
    sithCogParseTest_hostServices.pFileGets     = sithCogParseTest_FileGets;
    sithCogParseTest_hostServices.pFileWrite    = NULL;

    sith_g_pHS = &sithCogParseTest_hostServices;
    std_g_pHS  = &sithCogParseTest_hostServices;
    sithCogParseTest_scratchSeq = 0;

    // The world area compiles stdConffile.c once, seam'd to sithThingTest's counting allocator
    // (stdMemory_Malloc/Free -> sithThingTest_Memory*). Its defaults cap a single allocation at
    // 0 bytes, so reset it here: the group must pass when run alone or before the sithThing
    // group in the merged sithTests executable, not only after it.
    sithThingTest_ResetAllocationFailure();
}

TEST_TEAR_DOWN(sithCogParse)
{
    sith_g_pHS = sithCogParseTest_pPreviousSithHS;
    std_g_pHS  = sithCogParseTest_pPreviousStdHS;
}

TEST(sithCogParse, TestHighByteCommentLoadsLikeAscii)
{
    // Test A: byte 0xEB ("ë") in a code comment. Without the lexer fix this reads yy_ec[-21]
    // and the sanitizer build loops forever; with it the byte is the "other character" class
    // and the whole comment is skipped, exactly as the ASCII 'e' case.
    char aHighPath[SITHCOGPARSETEST_PATHSIZE];
    char aCtrlPath[SITHCOGPARSETEST_PATHSIZE];
    sithCogParseTest_MakeScratchName(aHighPath, sizeof(aHighPath), "a_high");
    sithCogParseTest_MakeScratchName(aCtrlPath, sizeof(aCtrlPath), "a_ctrl");

    char aHighText[sizeof(sithCogParseTest_aControlText)];
    STD_COPYMEM(aHighText, sithCogParseTest_aControlText, sizeof(aHighText));
    // The 'e' inside "Meroe" stands for the accented "ë" (0xEB).
    char* pE = strstr(aHighText, "Meroe");
    TEST_ASSERT_NOT_NULL(pE);
    pE[4] = (char)0xEB;

    SithCogParseTestResult highResult, controlResult;
    sithCogParseTest_RunScript(aHighPath, aHighText, sizeof(aHighText) - 1u, &highResult);
    sithCogParseTest_RunScript(aCtrlPath, sithCogParseTest_aControlText, sizeof(sithCogParseTest_aControlText) - 1u, &controlResult);

    sithCogParseTest_AssertSameResult(&highResult, &controlResult);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(0u, controlResult.numSymbolRefs, "control parse unexpectedly produced symbol refs");
}

TEST(sithCogParse, TestHighByteAcuteLoadsLikeAscii)
{
    // Test B: the same, with byte 0xE1 ("á") instead of 0xEB.
    char aHighPath[SITHCOGPARSETEST_PATHSIZE];
    char aCtrlPath[SITHCOGPARSETEST_PATHSIZE];
    sithCogParseTest_MakeScratchName(aHighPath, sizeof(aHighPath), "b_high");
    sithCogParseTest_MakeScratchName(aCtrlPath, sizeof(aCtrlPath), "b_ctrl");

    char aHighText[sizeof(sithCogParseTest_aControlText)];
    STD_COPYMEM(aHighText, sithCogParseTest_aControlText, sizeof(aHighText));
    char* pE = strstr(aHighText, "Meroe");
    TEST_ASSERT_NOT_NULL(pE);
    pE[4] = (char)0xE1;

    SithCogParseTestResult highResult, controlResult;
    sithCogParseTest_RunScript(aHighPath, aHighText, sizeof(aHighText) - 1u, &highResult);
    sithCogParseTest_RunScript(aCtrlPath, sithCogParseTest_aControlText, sizeof(sithCogParseTest_aControlText) - 1u, &controlResult);

    sithCogParseTest_AssertSameResult(&highResult, &controlResult);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(0u, controlResult.numSymbolRefs, "control parse unexpectedly produced symbol refs");
}

TEST_GROUP_RUNNER(sithCogParse)
{
    RUN_TEST_CASE(sithCogParse, TestHighByteCommentLoadsLikeAscii);
    RUN_TEST_CASE(sithCogParse, TestHighByteAcuteLoadsLikeAscii);
}
