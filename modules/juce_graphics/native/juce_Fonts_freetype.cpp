/*
  ==============================================================================

   This file is part of the JUCE framework.
   Copyright (c) Raw Material Software Limited

   JUCE is an open source framework subject to commercial or open source
   licensing.

   By downloading, installing, or using the JUCE framework, or combining the
   JUCE framework with any other source code, object code, content or any other
   copyrightable work, you agree to the terms of the JUCE End User Licence
   Agreement, and all incorporated terms including the JUCE Privacy Policy and
   the JUCE Website Terms of Service, as applicable, which will bind you. If you
   do not agree to the terms of these agreements, we will not license the JUCE
   framework to you, and you must discontinue the installation or download
   process and cease use of the JUCE framework.

   JUCE End User Licence Agreement: https://juce.com/legal/juce-9-licence/
   JUCE Privacy Policy: https://juce.com/juce-privacy-policy
   JUCE Website Terms of Service: https://juce.com/juce-website-terms-of-service/

   Or:

   You may also use this code under the terms of the AGPLv3:
   https://www.gnu.org/licenses/agpl-3.0.en.html

   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL
   WARRANTIES, WHETHER EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF
   MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE, ARE DISCLAIMED.

  ==============================================================================
*/

namespace juce
{

#if JUCE_USE_FONTCONFIG
using FcConfigPtr  = std::unique_ptr<FcConfig,  FunctionPointerDestructor<FcConfigDestroy>>;
using FcPatternPtr = std::unique_ptr<FcPattern, FunctionPointerDestructor<FcPatternDestroy>>;
using FcCharSetPtr = std::unique_ptr<FcCharSet, FunctionPointerDestructor<FcCharSetDestroy>>;
using FcLangSetPtr = std::unique_ptr<FcLangSet, FunctionPointerDestructor<FcLangSetDestroy>>;
#endif

JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wredundant-decls")

extern "C"
{
    // Available since FT 2.13.1, so not available on Ubuntu 20.04 for example
    [[gnu::weak]] FT_Error FT_Get_Default_Named_Instance (FT_Face, FT_UInt*);

    // Unavailable on Ubuntu 18.04
    [[gnu::weak]] FT_Error FT_Done_MM_Var (FT_Library, FT_MM_Var*);
    [[gnu::weak]] FT_Error FT_Set_Named_Instance (FT_Face, FT_UInt);

   #if JUCE_USE_FONTCONFIG
    // Available since fontconfig 2.17
    [[gnu::weak]] void FcConfigSetDefaultSubstitute (FcConfig*, FcPattern*);
   #endif
} // extern "C"

struct FTLibWrapper final : public ReferenceCountedObject
{
    FTLibWrapper()
    {
        if (FT_Init_FreeType (&library) != 0)
        {
            library = {};
            DBG ("Failed to initialize FreeType");
        }
    }

    ~FTLibWrapper()
    {
        if (library != nullptr)
            FT_Done_FreeType (library);
    }

   #if JUCE_USE_FONTCONFIG
    const FcConfigPtr fcConfig { FcInitLoadConfigAndFonts() };
   #endif

    FT_Library library = {};

    using Ptr = ReferenceCountedObjectPtr<FTLibWrapper>;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FTLibWrapper)
};

//==============================================================================
struct FTFaceWrapper final : public ReferenceCountedObject
{
    using Ptr = ReferenceCountedObjectPtr<FTFaceWrapper>;

    static FTFaceWrapper::Ptr selectUnicodeCharmap (FTFaceWrapper::Ptr face)
    {
        if (face != nullptr)
            if (FT_Select_Charmap (face->face, ft_encoding_unicode) != 0)
                FT_Set_Charmap (face->face, face->face->charmaps[0]);

        return face;
    }

    static FTFaceWrapper::Ptr from (const FTLibWrapper::Ptr& ftLib, const File& file, int faceIndex)
    {
        FT_Face result{};

        if (FT_New_Face (ftLib->library, file.getFullPathName().toUTF8(), faceIndex, &result) != 0)
            return {};

        return selectUnicodeCharmap (new FTFaceWrapper (ftLib, result));
    }

    static FTFaceWrapper::Ptr from (const FTLibWrapper::Ptr& ftLib, const void* data, size_t dataSize, int faceIndex)
    {
        MemoryBlock storage (data, dataSize);
        FT_Face result{};
        if (FT_New_Memory_Face (ftLib->library,
                                static_cast<const FT_Byte*> (storage.getData()),
                                (FT_Long) storage.getSize(),
                                faceIndex,
                                &result) != 0)
            return {};

        return selectUnicodeCharmap (new FTFaceWrapper (ftLib, result, std::move (storage)));
    }

    template <typename Callback>
    bool forEachStyleDefaultFirst (Callback&& callback) const
    {
        const auto numInstances = std::invoke ([&]() -> FT_UInt
        {
            if (FT_Done_MM_Var == nullptr)
                return 0;

            if (FT_MM_Var* ftMmVar{}; FT_Get_MM_Var (face, &ftMmVar) == 0)
            {
                const ScopeGuard scope { [&] { FT_Done_MM_Var (library->library, ftMmVar); } };
                return ftMmVar->num_namedstyles;
            }

            return 0;
        });

        if (numInstances == 0)
            return false;

        const auto defaultInstance = std::invoke ([&]() -> FT_UInt
        {
            if (FT_Get_Default_Named_Instance == nullptr)
                return 0;

            if (FT_UInt result{}; FT_Get_Default_Named_Instance (face, &result) == 0)
                return result;

            return 0;
        });

        callback (defaultInstance);

        for (FT_UInt i = 0; i < numInstances; ++i)
            if (i + 1 != defaultInstance)
                callback (i + 1);

        return true;
    }

    FTFaceWrapper (const FTLibWrapper::Ptr& ftLib, FT_Face faceIn, MemoryBlock mb = {})
        : library (ftLib), savedFaceData (std::move (mb)), face (faceIn) {}

    ~FTFaceWrapper()
    {
        if (face != nullptr)
            FT_Done_Face (face);
    }

    FTLibWrapper::Ptr library;
    MemoryBlock savedFaceData;
    FT_Face face = {};

    JUCE_LEAK_DETECTOR (FTFaceWrapper)
};

//==============================================================================
class FTTypefaceList final : private DeletedAtShutdown
{
public:
    FTTypefaceList()
    {
        scanFontPaths (getDefaultFontDirectories());
    }

    ~FTTypefaceList() override
    {
        clearSingletonInstance();
    }

    //==============================================================================
    struct KnownTypeface
    {
        explicit KnownTypeface (const FTFaceWrapper& face)
           : family (face.face->family_name),
             style (face.face->style_name),
             faceIndex ((int) face.face->face_index),
             flags (((face.face->style_flags & FT_STYLE_FLAG_BOLD) ? bold : 0)
                  | ((face.face->style_flags & FT_STYLE_FLAG_ITALIC) ? italic : 0)
                  | ((face.face->face_flags & FT_FACE_FLAG_FIXED_WIDTH) ? monospaced : 0)
                  | (isFaceSansSerif (family) ? sansSerif : 0))
        {
        }

        virtual ~KnownTypeface() = default;
        virtual FTFaceWrapper::Ptr create (FTLibWrapper::Ptr) const = 0;
        virtual bool holdsFace (FTFaceWrapper::Ptr) const { return false; }

        enum Flag
        {
            bold = 1 << 0,
            italic = 1 << 1,
            monospaced = 1 << 2,
            sansSerif = 1 << 3,
        };

        const String family, style;
        const int faceIndex;
        const int flags;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KnownTypeface)
    };

    struct FileTypeface : public KnownTypeface
    {
        FileTypeface (const FTFaceWrapper& face, const File& fileIn)
            : KnownTypeface (face), file (fileIn) {}

        FTFaceWrapper::Ptr create (FTLibWrapper::Ptr lib) const override
        {
            return FTFaceWrapper::from (lib, file, faceIndex);
        }

        const File file;
    };

    struct CachedTypeface : public KnownTypeface
    {
        explicit CachedTypeface (FTFaceWrapper::Ptr ptr)
            : KnownTypeface (*ptr), face (ptr) {}

        FTFaceWrapper::Ptr create (FTLibWrapper::Ptr) const override
        {
            return face;
        }

        bool holdsFace (FTFaceWrapper::Ptr p) const override
        {
            return face == p;
        }

        FTFaceWrapper::Ptr face;
    };

    using Cache = std::vector<std::unique_ptr<KnownTypeface>>;

    //==============================================================================
    FTFaceWrapper::Ptr createFace (const void* data, size_t dataSize, int index)
    {
        return FTFaceWrapper::from (library, data, dataSize, index);
    }

    FTFaceWrapper::Ptr createFace (const File& file, int index)
    {
        return FTFaceWrapper::from (library, file, index);
    }

    FTFaceWrapper::Ptr createFace (const String& fontName, const String& fontStyle)
    {
        auto ftFace = matchTypeface (fontName, fontStyle);

        if (ftFace == nullptr)  ftFace = matchTypeface (fontName, "Regular");
        if (ftFace == nullptr)  ftFace = matchTypeface (fontName, {});

        if (ftFace != nullptr)
            return ftFace->create (library);

        return nullptr;
    }

    //==============================================================================
    StringArray findAllFamilyNames() const
    {
        std::set<String> set;

        for (const auto& face : faces)
            set.insert (face->family);

        StringArray s;

        for (const auto& family : set)
            s.add (family);

        return s;
    }

    StringArray findAllTypefaceStyles (const String& family) const
    {
        StringArray s;

        for (const auto& face : faces)
            if (face->family == family)
                s.addIfNotAlreadyThere (face->style);

        // scanFontPaths ensures that regular styles are ordered before other styles
        return s;
    }

    void scanFontPaths (const StringArray& paths)
    {
        for (auto& path : paths)
        {
            for (const auto& iter : RangedDirectoryIterator (File::getCurrentWorkingDirectory().getChildFile (path), true))
            {
                if (iter.getFile().hasFileExtension ("ttf;otf"))
                    scanFont (iter.getFile());
            }
        }
    }

    void getMonospacedNames (StringArray& monoSpaced) const
    {
        for (const auto& face : faces)
            if (face->flags & KnownTypeface::monospaced)
                monoSpaced.addIfNotAlreadyThere (face->family);
    }

    void getSerifNames (StringArray& serif) const
    {
        for (const auto& face : faces)
            if ((face->flags & (KnownTypeface::sansSerif | KnownTypeface::monospaced)) == 0)
                serif.addIfNotAlreadyThere (face->family);
    }

    void getSansSerifNames (StringArray& sansSerif) const
    {
        for (const auto& face : faces)
            if (face->flags & KnownTypeface::sansSerif)
                sansSerif.addIfNotAlreadyThere (face->family);
    }

    void addMemoryFaces (Span<const FTFaceWrapper::Ptr> ptr)
    {
        if (ptr.empty())
            return;

        auto cached = std::make_unique<CachedTypeface> (ptr.front());
        auto insertionPoint = findInsertionPoint (*cached);

        for (const auto& p : ptr)
            insertionPoint = std::next (faces.insert (insertionPoint, std::make_unique<CachedTypeface> (p)));
    }

    void removeMemoryFaces (Span<const FTFaceWrapper::Ptr> ptr)
    {
        for (const auto& p : ptr)
        {
            faces.erase (std::remove_if (faces.begin(), faces.end(), [&] (const std::unique_ptr<KnownTypeface>& tf)
            {
                return tf->holdsFace (p);
            }), faces.end());
        }
    }

    JUCE_DECLARE_SINGLETON_SINGLETHREADED_MINIMAL_INLINE (FTTypefaceList)

    FTLibWrapper::Ptr getLibrary() const { return library; }

private:
    void resort()
    {
        std::sort (faces.begin(), faces.end(), [] (const auto& a, const auto& b)
        {
            const auto tie = [] (const KnownTypeface& t)
            {
                return std::make_tuple (t.family,
                                        t.flags,
                                        t.style,
                                        t.faceIndex);
            };

            return tie (*a) < tie (*b);
        });
    }

    FTLibWrapper::Ptr library = new FTLibWrapper;
    Cache faces;

    static StringArray getDefaultFontDirectories();

    void scanFont (const File& file)
    {
        for (auto faceIndex = 0;; ++faceIndex)
        {
            if (auto face = FTFaceWrapper::from (library, file, faceIndex); face != nullptr && face->face != nullptr)
            {
                auto insertionPoint = findInsertionPoint (FileTypeface (*face, file));

                const auto handledNamedStyles = FT_Set_Named_Instance != nullptr && face->forEachStyleDefaultFirst ([&] (auto index)
                {
                    const auto err = FT_Set_Named_Instance (face->face, index);
                    jassertquiet (err == 0);
                    insertionPoint = std::next (faces.insert (insertionPoint, std::make_unique<FileTypeface> (*face, file)));
                });

                if (! handledNamedStyles)
                {
                    insertionPoint = std::next (faces.insert (insertionPoint, std::make_unique<FileTypeface> (*face, file)));
                }
            }
            else
            {
                break;
            }
        }
    }

    std::vector<std::unique_ptr<KnownTypeface>>::const_iterator findInsertionPoint (const KnownTypeface& tf)
    {
        struct Comparator
        {
            static auto tie (const KnownTypeface& t)
            {
                return std::make_tuple (t.family, t.flags, t.style, t.faceIndex);
            }

            bool operator() (const KnownTypeface& a, const std::unique_ptr<KnownTypeface>& b)
            {
                return tie (a) < tie (*b);
            }

            bool operator() (const std::unique_ptr<KnownTypeface>& a, const KnownTypeface& b)
            {
                return tie (*a) < tie (b);
            }

            bool operator() (const std::unique_ptr<KnownTypeface>& a, const std::unique_ptr<KnownTypeface>& b)
            {
                return tie (*a) < tie (*b);
            }

            bool operator() (const KnownTypeface& a, const KnownTypeface& b)
            {
                return tie (a) < tie (b);
            }
        };

        return std::upper_bound (faces.begin(), faces.end(), tf, Comparator{});
    }

    const KnownTypeface* matchTypeface (const String& familyName, const String& style) const noexcept
    {
        for (const auto& face : faces)
            if (face->family == familyName && (face->style.equalsIgnoreCase (style) || style.isEmpty()))
                return face.get();

        return nullptr;
    }

    static bool isFaceSansSerif (const String& family)
    {
        static const char* sansNames[] = { "Sans", "Verdana", "Arial", "Ubuntu" };

        for (auto* name : sansNames)
            if (family.containsIgnoreCase (name))
                return true;

        return false;
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FTTypefaceList)
};

//==============================================================================
class FreeTypeTypeface final : public Typeface
{
    using Ptr = ReferenceCountedObjectPtr<FreeTypeTypeface>;

public:
    Typeface::Ptr cloneWithVariableSettings (Span<const FontVariableSetting> settings) const override
    {
        auto newFreeTypeFace = cloneFace();

        if (newFreeTypeFace == nullptr)
            return {};

        // FreeType uses a 16.16 fixed-point format (FT_Fixed) to represent fractional values.
        // Multiplying or dividing by 65536 allows us to convert to and from float.
        static constexpr float ftFixedMultiplier = 65536.0f;
        static auto floatToFTFixed = [] (float v)
        {
            return (FT_Fixed) (v * ftFixedMultiplier);
        };

        const auto& registry = getNativeDetails()->getVariableRegistry();
        auto sanitisedVariables = registry->sanitiseVariables (settings);

        const auto numAxes = std::invoke ([&]() -> FT_UInt
        {
            if (FT_Done_MM_Var == nullptr)
                return 0;

            if (FT_MM_Var* ftMmVar{}; FT_Get_MM_Var (newFreeTypeFace->face, &ftMmVar) == 0)
            {
                const ScopeGuard scope { [&] { FT_Done_MM_Var (newFreeTypeFace->library->library, ftMmVar); } };
                return ftMmVar->num_axis;
            }

            jassertfalse;
            return 0;
        });

        std::vector<FT_Fixed> coords (numAxes);
        FT_Get_Var_Design_Coordinates (newFreeTypeFace->face,
                                       (FT_UInt) coords.size(),
                                       coords.data());

        // We have to apply the variables in their original order.
        // Thankfully we have that information in the registry.
        for (const auto& var : settings)
        {
            if (auto index = registry->getOriginalIndexForTag (var.tag))
                coords[*index] = floatToFTFixed (var.value);
        }

        FT_Set_Var_Design_Coordinates (newFreeTypeFace->face,
                                       (FT_UInt) coords.size(),
                                       coords.data());

        HbFace hbFace { hb_ft_face_create_referenced (newFreeTypeFace->face), IncrementRef::no };
        HbFont hb { hb_font_create (hbFace.get()), IncrementRef::no };

        return new FreeTypeTypeface (std::move (newFreeTypeFace),
                                     std::move (hb),
                                     registry,
                                     std::move (sanitisedVariables));
    }

    static Ptr from (const Font& font)
    {
        const auto name = font.getTypefaceName();
        const auto style = font.getTypefaceStyle();

        auto face = FTTypefaceList::getInstance()->createFace (name, style);

        if (face == nullptr)
            return {};

        HbFace hbFace { hb_ft_face_create_referenced (face->face), IncrementRef::no };
        HbFont hb { hb_font_create (hbFace.get()), IncrementRef::no };

        if (hb == nullptr)
            return {};

        FontStyleHelpers::initSynthetics (hb.get(), font);
        return new FreeTypeTypeface (face, std::move (hb));
    }

    static Ptr from (Span<const std::byte> data, int index = 0)
    {
        auto face = FTTypefaceList::getInstance()->createFace (data.data(), data.size(), index);

        if (face == nullptr)
            return {};

        HbFace hbFace { hb_ft_face_create_referenced (face->face), IncrementRef::no };
        HbFont hb { hb_font_create (hbFace.get()), IncrementRef::no };

        if (hb == nullptr)
            return {};

        return new FreeTypeTypeface (face, std::move (hb));
    }

    Typeface::Ptr createSystemFallback ([[maybe_unused]] const String& text,
                                        [[maybe_unused]] const String& language) const override
    {
       #if JUCE_USE_FONTCONFIG
        auto* cache = TypefaceFileCache::getInstance();

        if (cache == nullptr)
            return {};

        const auto makeBasicPattern = [&]
        {
            FcPatternPtr pattern { FcPatternCreate() };

            {
                FcValue value{};
                value.type = FcTypeString;
                value.u.s = unalignedPointerCast<const FcChar8*> (ftFace->face->style_name);
                FcPatternAdd (pattern.get(), FC_STYLE, value, FcFalse);
            }

            {
                const FcCharSetPtr charset { FcCharSetCreate() };
                for (const auto& character : text)
                    FcCharSetAddChar (charset.get(), (FcChar32) character);
                FcPatternAddCharSet (pattern.get(), FC_CHARSET, charset.get());
            }

            if (language.isNotEmpty())
            {
                const FcLangSetPtr langset { FcLangSetCreate() };
                FcLangSetAdd (langset.get(), unalignedPointerCast<const FcChar8*> (language.toRawUTF8()));
                FcPatternAddLangSet (pattern.get(), FC_LANG, langset.get());
            }

            return pattern;
        };

        const auto coversText = [&] (const Typeface::Ptr& typeface)
        {
            return typeface != nullptr
                && (text.isEmpty() || typeface->getNominalGlyphForCodepoint (*text.getCharPointer()).has_value());
        };

        const auto fallbackWithFamily = std::invoke ([&]
        {
            auto pattern = makeBasicPattern();

            FcValue value{};
            value.type = FcTypeString;
            value.u.s = unalignedPointerCast<const FcChar8*> (ftFace->face->family_name);
            FcPatternAddWeak (pattern.get(), FC_FAMILY, value, FcFalse);

            return fromPattern (pattern.get());
        });

        if (coversText (fallbackWithFamily))
            return fallbackWithFamily;

        if (const auto fallbackWithoutFamily = fromPattern (makeBasicPattern().get()); coversText (fallbackWithoutFamily))
            return fallbackWithoutFamily;

        return {};
       #else
        // Font substitution will not work unless fontconfig is enabled.
        jassertfalse;
        return nullptr;
       #endif
    }

    const Native* getNativeDetails() const override
    {
        return native.get();
    }

    static Typeface::Ptr findSystemTypeface()
    {
       #if JUCE_USE_FONTCONFIG
        FcPatternPtr pattern { FcNameParse (unalignedPointerCast<const FcChar8*> ("system-ui")) };
        return fromPattern (pattern.get());
       #else
        return nullptr;
       #endif
    }

private:
    FTFaceWrapper::Ptr cloneFace() const
    {
        auto blob = getNativeDetails()->getBlob();

        unsigned int blobSize = 0;
        const auto* data = hb_blob_get_data (blob.get(), &blobSize);

        return FTFaceWrapper::from (FTTypefaceList::getInstance()->getLibrary(),
                                    data,
                                    blobSize,
                                    0);
    }

   #if JUCE_USE_FONTCONFIG
    static Typeface::Ptr fromPattern (FcPattern* pattern)
    {
        auto* cache = TypefaceFileCache::getInstance();

        if (cache == nullptr)
            return {};

        const auto library = FTTypefaceList::getInstance()->getLibrary();

        FcConfigSubstitute (library->fcConfig.get(), pattern, FcMatchPattern);

        // Where this function exists, FcDefaultSubstitute makes fontconfig load its process-wide
        // configuration as well as ours, and that configuration is only freed by FcFini
        if (FcConfigSetDefaultSubstitute != nullptr)
            FcConfigSetDefaultSubstitute (library->fcConfig.get(), pattern);
        else
            FcDefaultSubstitute (pattern);

        FcResult result{};
        const FcPatternPtr matched { FcFontMatch (library->fcConfig.get(), pattern, &result) };

        if (result != FcResultMatch)
            return {};

        FcChar8* fileString{};
        if (FcPatternGetString (matched.get(), FC_FILE, 0, &fileString) != FcResultMatch)
            return {};

        int index{};
        if (FcPatternGetInteger (matched.get(), FC_INDEX, 0, &index) != FcResultMatch)
            return {};

        const File file { String { CharPointer_UTF8 { unalignedPointerCast<const char*> (fileString) } } };

        return cache->get ({ file, index }, [] (const TypefaceFileAndIndex& f) -> Ptr
        {
            auto face = FTTypefaceList::getInstance()->createFace (f.file, f.index);

            if (face == nullptr)
                return {};

            HbFace hbFace { hb_ft_face_create_referenced (face->face), IncrementRef::no };
            HbFont cachedFont { hb_font_create (hbFace.get()), IncrementRef::no };

            if (cachedFont == nullptr)
                return {};

            return new FreeTypeTypeface (face, std::move (cachedFont));
        });
    }
   #endif

    static TypefaceVerticalMetrics getNativeMetrics (FTFaceWrapper::Ptr ftFace)
    {
        const auto upem = (float) ftFace->face->units_per_EM;
        const auto ascent = (float) std::abs (ftFace->face->ascender) / upem;
        const auto descent = (float) std::abs (ftFace->face->descender) / upem;
        const auto lineGap = (float) std::abs (ftFace->face->height) / upem - (ascent + descent);

        return { ascent, descent, lineGap };
    }

    FreeTypeTypeface (FTFaceWrapper::Ptr ftFaceIn,
                      HbFont hbIn,
                      std::shared_ptr<VariableAxisRegistry> variableAxisRegistry = {},
                      std::vector<FontVariableSetting> settings = {})
        : FreeTypeTypeface (ftFaceIn,
                            std::make_unique<Native> (TypefaceNativeOptions { std::move (hbIn),
                                                                              getNativeMetrics (ftFaceIn),
                                                                              std::move (settings),
                                                                              {},
                                                                              {},
                                                                              variableAxisRegistry }))
    {
    }

    FreeTypeTypeface (FTFaceWrapper::Ptr ftFaceIn, std::unique_ptr<Native> nativeIn)
        : Typeface (nativeIn->getTypefaceName(), nativeIn->getTypefaceStyle()),
          ftFace (ftFaceIn),
          native (std::move (nativeIn))
    {
    }

    FTFaceWrapper::Ptr ftFace;
    std::unique_ptr<Native> native;

    JUCE_DECLARE_NON_COPYABLE (FreeTypeTypeface)
};

auto Typeface::createFromFontImpl (const Font& font) -> Ptr
{
    return FreeTypeTypeface::from (font);
}

auto Typeface::createFromDataImpl (Span<const std::byte> data) -> Ptr
{
    return FreeTypeTypeface::from (data);
}

auto Typeface::findSystemTypeface() -> Ptr
{
    return FreeTypeTypeface::findSystemTypeface();
}

} // namespace juce
