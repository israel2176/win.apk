// Made by tools/gen_icu_ndk.py from the NDK's unicode/*.h: the functions of its libicu.so.
#define WINAPK_ICU_NDK_FUNCTIONS(X) \
    X(u_charAge, void(int32_t, void*)) \
    X(u_charDigitValue, int32_t(int32_t)) \
    X(u_charDirection, int32_t(int32_t)) \
    X(u_charFromName, int32_t(int32_t, void*, void*)) \
    X(u_charMirror, int32_t(int32_t)) \
    X(u_charName, int32_t(int32_t, int32_t, void*, int32_t, void*)) \
    X(u_charType, int8_t(int32_t)) \
    X(u_countChar32, int32_t(void*, int32_t)) \
    X(u_digit, int32_t(int32_t, int8_t)) \
    X(u_errorName, void*(int32_t)) \
    X(u_foldCase, int32_t(int32_t, uint32_t)) \
    X(u_forDigit, int32_t(int32_t, int8_t)) \
    X(u_getBidiPairedBracket, int32_t(int32_t)) \
    X(u_getCombiningClass, uint8_t(int32_t)) \
    X(u_getIntPropertyMaxValue, int32_t(int32_t)) \
    X(u_getIntPropertyMinValue, int32_t(int32_t)) \
    X(u_getIntPropertyValue, int32_t(int32_t, int32_t)) \
    X(u_getNumericValue, double(int32_t)) \
    X(u_getPropertyEnum, int32_t(void*)) \
    X(u_getPropertyName, void*(int32_t, int32_t)) \
    X(u_getPropertyValueEnum, int32_t(int32_t, void*)) \
    X(u_getPropertyValueName, void*(int32_t, int32_t, int32_t)) \
    X(u_getUnicodeVersion, void(void*)) \
    X(u_getVersion, void(void*)) \
    X(u_hasBinaryProperty, int8_t(int32_t, int32_t)) \
    X(u_isIDIgnorable, int8_t(int32_t)) \
    X(u_isIDPart, int8_t(int32_t)) \
    X(u_isIDStart, int8_t(int32_t)) \
    X(u_isISOControl, int8_t(int32_t)) \
    X(u_isJavaIDPart, int8_t(int32_t)) \
    X(u_isJavaIDStart, int8_t(int32_t)) \
    X(u_isJavaSpaceChar, int8_t(int32_t)) \
    X(u_isMirrored, int8_t(int32_t)) \
    X(u_isUAlphabetic, int8_t(int32_t)) \
    X(u_isULowercase, int8_t(int32_t)) \
    X(u_isUUppercase, int8_t(int32_t)) \
    X(u_isUWhiteSpace, int8_t(int32_t)) \
    X(u_isWhitespace, int8_t(int32_t)) \
    X(u_isalnum, int8_t(int32_t)) \
    X(u_isalpha, int8_t(int32_t)) \
    X(u_isbase, int8_t(int32_t)) \
    X(u_isblank, int8_t(int32_t)) \
    X(u_iscntrl, int8_t(int32_t)) \
    X(u_isdefined, int8_t(int32_t)) \
    X(u_isdigit, int8_t(int32_t)) \
    X(u_isgraph, int8_t(int32_t)) \
    X(u_islower, int8_t(int32_t)) \
    X(u_isprint, int8_t(int32_t)) \
    X(u_ispunct, int8_t(int32_t)) \
    X(u_isspace, int8_t(int32_t)) \
    X(u_istitle, int8_t(int32_t)) \
    X(u_isupper, int8_t(int32_t)) \
    X(u_isxdigit, int8_t(int32_t)) \
    X(u_memcasecmp, int32_t(void*, void*, int32_t, uint32_t)) \
    X(u_memchr, void*(void*, uint16_t, int32_t)) \
    X(u_memchr32, void*(void*, int32_t, int32_t)) \
    X(u_memcmp, int32_t(void*, void*, int32_t)) \
    X(u_memcmpCodePointOrder, int32_t(void*, void*, int32_t)) \
    X(u_memcpy, void*(void*, void*, int32_t)) \
    X(u_memmove, void*(void*, void*, int32_t)) \
    X(u_memrchr, void*(void*, uint16_t, int32_t)) \
    X(u_memrchr32, void*(void*, int32_t, int32_t)) \
    X(u_memset, void*(void*, uint16_t, int32_t)) \
    X(u_strCaseCompare, int32_t(void*, int32_t, void*, int32_t, uint32_t, void*)) \
    X(u_strCompare, int32_t(void*, int32_t, void*, int32_t, int8_t)) \
    X(u_strFindFirst, void*(void*, int32_t, void*, int32_t)) \
    X(u_strFindLast, void*(void*, int32_t, void*, int32_t)) \
    X(u_strFoldCase, int32_t(void*, int32_t, void*, int32_t, uint32_t, void*)) \
    X(u_strFromUTF32, void*(void*, int32_t, void*, void*, int32_t, void*)) \
    X(u_strFromUTF32WithSub, void*(void*, int32_t, void*, void*, int32_t, int32_t, void*, void*)) \
    X(u_strFromUTF8, void*(void*, int32_t, void*, void*, int32_t, void*)) \
    X(u_strFromUTF8Lenient, void*(void*, int32_t, void*, void*, int32_t, void*)) \
    X(u_strFromUTF8WithSub, void*(void*, int32_t, void*, void*, int32_t, int32_t, void*, void*)) \
    X(u_strHasMoreChar32Than, int8_t(void*, int32_t, int32_t)) \
    X(u_strToLower, int32_t(void*, int32_t, void*, int32_t, void*, void*)) \
    X(u_strToTitle, int32_t(void*, int32_t, void*, int32_t, void*, void*, void*)) \
    X(u_strToUTF32, void*(void*, int32_t, void*, void*, int32_t, void*)) \
    X(u_strToUTF32WithSub, void*(void*, int32_t, void*, void*, int32_t, int32_t, void*, void*)) \
    X(u_strToUTF8, void*(void*, int32_t, void*, void*, int32_t, void*)) \
    X(u_strToUTF8WithSub, void*(void*, int32_t, void*, void*, int32_t, int32_t, void*, void*)) \
    X(u_strToUpper, int32_t(void*, int32_t, void*, int32_t, void*, void*)) \
    X(u_strcasecmp, int32_t(void*, void*, uint32_t)) \
    X(u_strcat, void*(void*, void*)) \
    X(u_strchr, void*(void*, uint16_t)) \
    X(u_strchr32, void*(void*, int32_t)) \
    X(u_strcmp, int32_t(void*, void*)) \
    X(u_strcmpCodePointOrder, int32_t(void*, void*)) \
    X(u_strcpy, void*(void*, void*)) \
    X(u_strcspn, int32_t(void*, void*)) \
    X(u_strlen, int32_t(void*)) \
    X(u_strncasecmp, int32_t(void*, void*, int32_t, uint32_t)) \
    X(u_strncat, void*(void*, void*, int32_t)) \
    X(u_strncmp, int32_t(void*, void*, int32_t)) \
    X(u_strncmpCodePointOrder, int32_t(void*, void*, int32_t)) \
    X(u_strncpy, void*(void*, void*, int32_t)) \
    X(u_strpbrk, void*(void*, void*)) \
    X(u_strrchr, void*(void*, uint16_t)) \
    X(u_strrchr32, void*(void*, int32_t)) \
    X(u_strrstr, void*(void*, void*)) \
    X(u_strspn, int32_t(void*, void*)) \
    X(u_strstr, void*(void*, void*)) \
    X(u_strtok_r, void*(void*, void*, void*)) \
    X(u_tolower, int32_t(int32_t)) \
    X(u_totitle, int32_t(int32_t)) \
    X(u_toupper, int32_t(int32_t)) \
    X(u_versionToString, void(void*, void*)) \
    X(ubidi_close, void(void*)) \
    X(ubidi_countParagraphs, int32_t(void*)) \
    X(ubidi_countRuns, int32_t(void*, void*)) \
    X(ubidi_getBaseDirection, int32_t(void*, int32_t)) \
    X(ubidi_getCustomizedClass, int32_t(void*, int32_t)) \
    X(ubidi_getDirection, int32_t(void*)) \
    X(ubidi_getLength, int32_t(void*)) \
    X(ubidi_getLevelAt, uint8_t(void*, int32_t)) \
    X(ubidi_getLevels, void*(void*, void*)) \
    X(ubidi_getLogicalIndex, int32_t(void*, int32_t, void*)) \
    X(ubidi_getLogicalMap, void(void*, void*, void*)) \
    X(ubidi_getLogicalRun, void(void*, int32_t, void*, void*)) \
    X(ubidi_getParaLevel, uint8_t(void*)) \
    X(ubidi_getParagraph, int32_t(void*, int32_t, void*, void*, void*, void*)) \
    X(ubidi_getParagraphByIndex, void(void*, int32_t, void*, void*, void*, void*)) \
    X(ubidi_getProcessedLength, int32_t(void*)) \
    X(ubidi_getReorderingMode, int32_t(void*)) \
    X(ubidi_getReorderingOptions, uint32_t(void*)) \
    X(ubidi_getResultLength, int32_t(void*)) \
    X(ubidi_getText, void*(void*)) \
    X(ubidi_getVisualIndex, int32_t(void*, int32_t, void*)) \
    X(ubidi_getVisualMap, void(void*, void*, void*)) \
    X(ubidi_getVisualRun, int32_t(void*, int32_t, void*, void*)) \
    X(ubidi_invertMap, void(void*, void*, int32_t)) \
    X(ubidi_isInverse, int8_t(void*)) \
    X(ubidi_isOrderParagraphsLTR, int8_t(void*)) \
    X(ubidi_open, void*()) \
    X(ubidi_openSized, void*(int32_t, int32_t, void*)) \
    X(ubidi_orderParagraphsLTR, void(void*, int8_t)) \
    X(ubidi_reorderLogical, void(void*, int32_t, void*)) \
    X(ubidi_reorderVisual, void(void*, int32_t, void*)) \
    X(ubidi_setContext, void(void*, void*, int32_t, void*, int32_t, void*)) \
    X(ubidi_setInverse, void(void*, int8_t)) \
    X(ubidi_setLine, void(void*, int32_t, int32_t, void*, void*)) \
    X(ubidi_setPara, void(void*, void*, int32_t, uint8_t, void*, void*)) \
    X(ubidi_setReorderingMode, void(void*, int32_t)) \
    X(ubidi_setReorderingOptions, void(void*, uint32_t)) \
    X(ubidi_writeReordered, int32_t(void*, void*, int32_t, uint16_t, void*)) \
    X(ubidi_writeReverse, int32_t(void*, int32_t, void*, int32_t, uint16_t, void*)) \
    X(ubrk_clone, void*(void*, void*)) \
    X(ubrk_close, void(void*)) \
    X(ubrk_countAvailable, int32_t()) \
    X(ubrk_current, int32_t(void*)) \
    X(ubrk_first, int32_t(void*)) \
    X(ubrk_following, int32_t(void*, int32_t)) \
    X(ubrk_getAvailable, void*(int32_t)) \
    X(ubrk_getRuleStatus, int32_t(void*)) \
    X(ubrk_getRuleStatusVec, int32_t(void*, void*, int32_t, void*)) \
    X(ubrk_isBoundary, int8_t(void*, int32_t)) \
    X(ubrk_last, int32_t(void*)) \
    X(ubrk_next, int32_t(void*)) \
    X(ubrk_open, void*(int32_t, void*, void*, int32_t, void*)) \
    X(ubrk_preceding, int32_t(void*, int32_t)) \
    X(ubrk_previous, int32_t(void*)) \
    X(ubrk_setText, void(void*, void*, int32_t, void*)) \
    X(ubrk_setUText, void(void*, void*, void*)) \
    X(ucol_clone, void*(void*, void*)) \
    X(ucol_close, void(void*)) \
    X(ucol_countAvailable, int32_t()) \
    X(ucol_getAttribute, int32_t(void*, int32_t, void*)) \
    X(ucol_getAvailable, void*(int32_t)) \
    X(ucol_getDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(ucol_getEquivalentReorderCodes, int32_t(int32_t, void*, int32_t, void*)) \
    X(ucol_getFunctionalEquivalent, int32_t(void*, int32_t, void*, void*, void*, void*)) \
    X(ucol_getKeywordValues, void*(void*, void*)) \
    X(ucol_getKeywordValuesForLocale, void*(void*, void*, int8_t, void*)) \
    X(ucol_getKeywords, void*(void*)) \
    X(ucol_getMaxVariable, int32_t(void*)) \
    X(ucol_getReorderCodes, int32_t(void*, void*, int32_t, void*)) \
    X(ucol_getSortKey, int32_t(void*, void*, int32_t, void*, int32_t)) \
    X(ucol_getStrength, int32_t(void*)) \
    X(ucol_mergeSortkeys, int32_t(void*, int32_t, void*, int32_t, void*, int32_t)) \
    X(ucol_open, void*(void*, void*)) \
    X(ucol_openAvailableLocales, void*(void*)) \
    X(ucol_openRules, void*(void*, int32_t, int32_t, int32_t, void*, void*)) \
    X(ucol_setAttribute, void(void*, int32_t, int32_t, void*)) \
    X(ucol_setMaxVariable, void(void*, int32_t, void*)) \
    X(ucol_setReorderCodes, void(void*, void*, int32_t, void*)) \
    X(ucol_setStrength, void(void*, int32_t)) \
    X(ucol_strcoll, int32_t(void*, void*, int32_t, void*, int32_t)) \
    X(ucol_strcollUTF8, int32_t(void*, void*, int32_t, void*, int32_t, void*)) \
    X(uenum_close, void(void*)) \
    X(uenum_count, int32_t(void*, void*)) \
    X(uenum_next, void*(void*, void*, void*)) \
    X(uenum_openCharStringsEnumeration, void*(void*, int32_t, void*)) \
    X(uenum_openUCharStringsEnumeration, void*(void*, int32_t, void*)) \
    X(uenum_reset, void(void*, void*)) \
    X(uenum_unext, void*(void*, void*, void*)) \
    X(uldn_close, void(void*)) \
    X(uldn_getContext, int32_t(void*, int32_t, void*)) \
    X(uldn_getDialectHandling, int32_t(void*)) \
    X(uldn_getLocale, void*(void*)) \
    X(uldn_keyDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uldn_keyValueDisplayName, int32_t(void*, void*, void*, void*, int32_t, void*)) \
    X(uldn_languageDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uldn_localeDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uldn_open, void*(void*, int32_t, void*)) \
    X(uldn_openForContext, void*(void*, void*, int32_t, void*)) \
    X(uldn_regionDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uldn_scriptCodeDisplayName, int32_t(void*, int32_t, void*, int32_t, void*)) \
    X(uldn_scriptDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uldn_variantDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_acceptLanguage, int32_t(void*, int32_t, void*, void*, int32_t, void*, void*)) \
    X(uloc_addLikelySubtags, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_canonicalize, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_countAvailable, int32_t()) \
    X(uloc_forLanguageTag, int32_t(void*, void*, int32_t, void*, void*)) \
    X(uloc_getAvailable, void*(int32_t)) \
    X(uloc_getBaseName, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getCharacterOrientation, int32_t(void*, void*)) \
    X(uloc_getCountry, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getDefault, void*()) \
    X(uloc_getDisplayCountry, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayKeyword, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayKeywordValue, int32_t(void*, void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayLanguage, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayScript, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayVariant, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getISO3Country, void*(void*)) \
    X(uloc_getISO3Language, void*(void*)) \
    X(uloc_getISOCountries, void*()) \
    X(uloc_getISOLanguages, void*()) \
    X(uloc_getKeywordValue, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getLanguage, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getLineOrientation, int32_t(void*, void*)) \
    X(uloc_getName, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getScript, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getVariant, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_isRightToLeft, int8_t(void*)) \
    X(uloc_minimizeSubtags, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_openKeywords, void*(void*, void*)) \
    X(uloc_setKeywordValue, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_toLanguageTag, int32_t(void*, void*, int32_t, int8_t, void*)) \
    X(uloc_toLegacyKey, void*(void*)) \
    X(uloc_toLegacyType, void*(void*, void*)) \
    X(uloc_toUnicodeLocaleKey, void*(void*)) \
    X(uloc_toUnicodeLocaleType, void*(void*, void*)) \
    X(ulocdata_getCLDRVersion, void(void*, void*)) \
    X(unorm2_append, int32_t(void*, void*, int32_t, int32_t, void*, int32_t, void*)) \
    X(unorm2_close, void(void*)) \
    X(unorm2_composePair, int32_t(void*, int32_t, int32_t)) \
    X(unorm2_getCombiningClass, uint8_t(void*, int32_t)) \
    X(unorm2_getDecomposition, int32_t(void*, int32_t, void*, int32_t, void*)) \
    X(unorm2_getNFCInstance, void*(void*)) \
    X(unorm2_getNFDInstance, void*(void*)) \
    X(unorm2_getNFKCCasefoldInstance, void*(void*)) \
    X(unorm2_getNFKCInstance, void*(void*)) \
    X(unorm2_getNFKDInstance, void*(void*)) \
    X(unorm2_getRawDecomposition, int32_t(void*, int32_t, void*, int32_t, void*)) \
    X(unorm2_hasBoundaryAfter, int8_t(void*, int32_t)) \
    X(unorm2_hasBoundaryBefore, int8_t(void*, int32_t)) \
    X(unorm2_isInert, int8_t(void*, int32_t)) \
    X(unorm2_isNormalized, int8_t(void*, void*, int32_t, void*)) \
    X(unorm2_normalize, int32_t(void*, void*, int32_t, void*, int32_t, void*)) \
    X(unorm2_normalizeSecondAndAppend, int32_t(void*, void*, int32_t, int32_t, void*, int32_t, void*)) \
    X(unorm2_quickCheck, int32_t(void*, void*, int32_t, void*)) \
    X(unorm2_spanQuickCheckYes, int32_t(void*, void*, int32_t, void*)) \
    X(uscript_breaksBetweenLetters, int8_t(int32_t)) \
    X(uscript_getCode, int32_t(void*, void*, int32_t, void*)) \
    X(uscript_getName, void*(int32_t)) \
    X(uscript_getSampleString, int32_t(int32_t, void*, int32_t, void*)) \
    X(uscript_getScript, int32_t(int32_t, void*)) \
    X(uscript_getScriptExtensions, int32_t(int32_t, void*, int32_t, void*)) \
    X(uscript_getShortName, void*(int32_t)) \
    X(uscript_getUsage, int32_t(int32_t)) \
    X(uscript_hasScript, int8_t(int32_t, int32_t)) \
    X(uscript_isCased, int8_t(int32_t)) \
    X(uscript_isRightToLeft, int8_t(int32_t)) \
    X(utext_char32At, int32_t(void*, int64_t)) \
    X(utext_clone, void*(void*, void*, int8_t, int8_t, void*)) \
    X(utext_close, void*(void*)) \
    X(utext_current32, int32_t(void*)) \
    X(utext_equals, int8_t(void*, void*)) \
    X(utext_extract, int32_t(void*, int64_t, int64_t, void*, int32_t, void*)) \
    X(utext_getNativeIndex, int64_t(void*)) \
    X(utext_moveIndex32, int8_t(void*, int32_t)) \
    X(utext_nativeLength, int64_t(void*)) \
    X(utext_next32, int32_t(void*)) \
    X(utext_next32From, int32_t(void*, int64_t)) \
    X(utext_openUChars, void*(void*, void*, int64_t, void*)) \
    X(utext_openUTF8, void*(void*, void*, int64_t, void*)) \
    X(utext_previous32, int32_t(void*)) \
    X(utext_previous32From, int32_t(void*, int64_t)) \
    X(utext_setNativeIndex, void(void*, int64_t)) \
    X(utrans_clone, void*(void*, void*)) \
    X(utrans_close, void(void*)) \
    X(utrans_openIDs, void*(void*)) \
    X(utrans_openInverse, void*(void*, void*)) \
    X(utrans_openU, void*(void*, int32_t, int32_t, void*, int32_t, void*, void*)) \
    X(utrans_setFilter, void(void*, void*, int32_t, void*)) \
    X(utrans_toRules, int32_t(void*, int8_t, void*, int32_t, void*)) \
    X(utrans_transIncrementalUChars, void(void*, void*, void*, int32_t, void*, void*)) \
    X(utrans_transUChars, void(void*, void*, void*, int32_t, int32_t, void*, void*))
