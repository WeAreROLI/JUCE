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

#if JUCE_INTERNAL_HAS_VST

#include <juce_audio_processors_headless/format_types/juce_VSTPluginFormatImpl.h>
#include <juce_audio_processors_headless/utilities/juce_CommonProcessorUtilities.h>

namespace juce
{

void VSTPluginFormatHeadless::findAllTypesForFile (OwnedArray<PluginDescription>& results,
                                                   const String& fileOrIdentifier)
{
    if (! fileMightContainThisPluginType (fileOrIdentifier))
        return;

    PluginDescription desc;
    desc.fileOrIdentifier = fileOrIdentifier;
    desc.uniqueId = desc.deprecatedUid = 0;

    auto instance = createAndUpdateDesc (*this, desc);

    if (instance == nullptr)
        return;

    if (instance->getVstCategory() != Vst2::kPlugCategShell)
    {
        // Normal plugin...
        results.add (new PluginDescription (desc));

        instance->dispatch (Vst2::effOpen, 0, 0, nullptr, 0);
    }
    else
    {
        // It's a shell plugin, so iterate all the subtypes...
        for (;;)
        {
            char shellEffectName [256] = { 0 };
            auto uid = (int) instance->dispatch (Vst2::effShellGetNextPlugin, 0, 0, shellEffectName, 0);

            if (uid == 0)
                break;

            desc.uniqueId = desc.deprecatedUid = uid;
            desc.name = shellEffectName;

            aboutToScanVSTShellPlugin (desc);

            std::unique_ptr<VSTPluginInstanceHeadless> shellInstance (createAndUpdateDesc (*this, desc));

            if (shellInstance != nullptr)
            {
                jassert (desc.deprecatedUid == uid);
                jassert (desc.uniqueId == uid);
                desc.hasSharedContainer = true;
                desc.name = shellEffectName;

                if (! arrayContainsPlugin (results, desc))
                    results.add (new PluginDescription (desc));
            }
        }
    }
}

void VSTPluginFormatHeadless::createPluginInstance (const PluginDescription& desc,
                                                    double sampleRate,
                                                    int blockSize,
                                                    PluginCreationCallback callback)
{
    createVstPluginInstance<VSTPluginInstanceHeadless> (*this, desc, sampleRate, blockSize, callback);
}

bool VSTPluginFormatHeadless::requiresUnblockedMessageThreadDuringCreation (const PluginDescription&) const
{
    return false;
}

bool VSTPluginFormatHeadless::fileMightContainThisPluginType (const String& fileOrIdentifier)
{
    auto f = File::createFileWithoutCheckingPath (fileOrIdentifier);

  #if JUCE_MAC || JUCE_IOS
    return f.isDirectory() && f.hasFileExtension (".vst");
  #elif JUCE_WINDOWS
    return f.existsAsFile() && f.hasFileExtension (".dll");
  #elif JUCE_LINUX || JUCE_BSD || JUCE_ANDROID
    return f.existsAsFile() && f.hasFileExtension (".so");
  #endif
}

String VSTPluginFormatHeadless::getNameOfPluginFromIdentifier (const String& fileOrIdentifier)
{
    return fileOrIdentifier;
}

bool VSTPluginFormatHeadless::pluginNeedsRescanning (const PluginDescription& desc)
{
    return File (desc.fileOrIdentifier).getLastModificationTime() != desc.lastFileModTime;
}

bool VSTPluginFormatHeadless::doesPluginStillExist (const PluginDescription& desc)
{
    return File (desc.fileOrIdentifier).exists();
}

StringArray VSTPluginFormatHeadless::searchPathsForPlugins (const FileSearchPath& directoriesToSearch, const bool recursive, bool)
{
    StringArray results;

    for (int j = 0; j < directoriesToSearch.getNumPaths(); ++j)
        recursiveFileSearch (results, directoriesToSearch [j], recursive);

    return results;
}

void VSTPluginFormatHeadless::recursiveFileSearch (StringArray& results, const File& dir, const bool recursive)
{
    // avoid allowing the dir iterator to be recursive, because we want to avoid letting it delve inside
    // .component or .vst directories.
    for (const auto& iter : RangedDirectoryIterator (dir, false, "*", File::findFilesAndDirectories))
    {
        auto f = iter.getFile();
        bool isPlugin = false;

        if (fileMightContainThisPluginType (f.getFullPathName()))
        {
            isPlugin = true;
            results.add (f.getFullPathName());
        }

        if (recursive && (! isPlugin) && f.isDirectory())
            recursiveFileSearch (results, f, true);
    }
}

FileSearchPath VSTPluginFormatHeadless::getDefaultLocationsToSearch()
{
    auto defaults = std::invoke ([]() -> FileSearchPath
    {
       #if JUCE_MAC
        return { "~/Library/Audio/Plug-Ins/VST;/Library/Audio/Plug-Ins/VST" };
       #elif JUCE_LINUX || JUCE_BSD || JUCE_ANDROID
        return { "/usr/lib/vst;/usr/local/lib/vst;~/.vst" };
       #elif JUCE_WINDOWS
        auto programFiles = File::getSpecialLocation (File::globalApplicationsDirectory).getFullPathName();

        FileSearchPath paths;
        paths.add (WindowsRegistry::getValue ("HKEY_LOCAL_MACHINE\\Software\\VST\\VSTPluginsPath"));
        paths.addIfNotAlreadyThere (programFiles + "\\Steinberg\\VstPlugins");
        paths.addIfNotAlreadyThere (programFiles + "\\VstPlugins");
        paths.removeRedundantPaths();
        return paths;
       #elif JUCE_IOS
        // on iOS you can only load plug-ins inside the hosts bundle folder
        CFUniquePtr<CFURLRef> relativePluginDir (CFBundleCopyBuiltInPlugInsURL (CFBundleGetMainBundle()));
        CFUniquePtr<CFURLRef> pluginDir (CFURLCopyAbsoluteURL (relativePluginDir.get()));

        CFUniquePtr<CFStringRef> path (CFURLCopyFileSystemPath (pluginDir.get(), kCFURLPOSIXPathStyle));
        return { String (CFStringGetCStringPtr (path.get(), kCFStringEncodingUTF8)) };
       #endif
    });

    FileSearchPath result { SystemStats::getEnvironmentVariable ("VST_PATH", "").replace (":", ";") };
    result.addPath (defaults);
    return result;
}

AudioPluginInstance* VSTPluginFormatHeadless::createCustomVSTFromMainCall (void* entryPointFunction,
                                                                           double initialSampleRate,
                                                                           int initialBufferSize)
{
    return createCustomVSTFromMainCallImpl<VSTPluginInstanceHeadless> (entryPointFunction, initialSampleRate, initialBufferSize).release();
}

AudioPluginInstance* VSTPluginFormatHeadless::getPluginInstanceFromVstEffectInterface (void* aEffect)
{
    if (auto* vstAEffect = reinterpret_cast<Vst2::AEffect*> (aEffect))
        if (auto* instanceVST = reinterpret_cast<VSTPluginInstanceHeadless*> (vstAEffect->resvd2))
            return dynamic_cast<AudioPluginInstance*> (instanceVST);

    return nullptr;
}

void VSTPluginFormatHeadless::aboutToScanVSTShellPlugin (const PluginDescription&) {}

//==============================================================================
//==============================================================================
#if JUCE_UNIT_TESTS

class VSTXMLInfoTests final : public UnitTest
{
public:
    VSTXMLInfoTests()
        : UnitTest ("VSTXMLInfo", UnitTestCategories::audioProcessors)
    {}

    void runTest() override
    {
        testCase ("The attributes of a param are read", [&]
        {
            const auto info = parse (R"(<Param id="3" name="Gain" label="dB" shortName="Gn, G" type="level"
                                               numberOfStates="5" defaultValue="0.5"/>)");

            const auto* param = info->getParamForID (3);
            expect (param != nullptr);

            if (param == nullptr)
                return;

            expectEquals (param->name, String ("Gain"));
            expectEquals (param->label, String ("dB"));
            expect (param->shortNames == StringArray ("Gn", "G"));
            expectEquals (param->type, String ("level"));
            expectEquals (param->numberOfStates, 5);
            expectEquals (param->defaultValue, 0.5f);
        });

        testCase ("Params are found by ID", [&]
        {
            const auto info = parse (R"(<Param id="0" name="Top"/>
                                        <Group name="Outer">
                                          <Param id="4" name="Outer"/>
                                          <Group name="Inner"><Param id="2" name="Inner"/></Group>
                                        </Group>)");

            expect (paramName (*info, 0) == String ("Top"));
            expect (paramName (*info, 4) == String ("Outer"));
            expect (paramName (*info, 2) == String ("Inner"));
            expect (paramName (*info, 1) == std::nullopt);
        });

        testCase ("The first param with an ID is used", [&]
        {
            const auto info = parse (R"(<Template name="t"><Param id="1" name="Template"/><Param id="2" name="Template"/></Template>
                                        <Group><Param id="1" name="Group"/></Group>
                                        <Group template="t"/>
                                        <Param id="1" name="Top"/>
                                        <Param id="2" name="Top"/>)");

            expect (paramName (*info, 1) == String ("Group"));
            expect (paramName (*info, 2) == String ("Template"));
        });

        testCase ("Templates are expanded with the variables of each group", [&]
        {
            const auto info = parse (R"(<Template name="osc">
                                          <Param id="offset" name="Level"/>
                                          <Param id="offset + 1" name="Pan"/>
                                          <Param id="offset+step-1" name="Tune"/>
                                        </Template>
                                        <Group name="Osc 1" template="osc" values="offset=10; step=5"/>
                                        <Group name="Osc 2" template="osc" values="offset=20;step=3"/>
                                        <Group name="Osc 3" template="missing" values="offset=30;step=3"/>)");

            expect (paramName (*info, 10) == String ("Level"));
            expect (paramName (*info, 11) == String ("Pan"));
            expect (paramName (*info, 14) == String ("Tune"));
            expect (paramName (*info, 20) == String ("Level"));
            expect (paramName (*info, 21) == String ("Pan"));
            expect (paramName (*info, 22) == String ("Tune"));
            expect (paramName (*info, 30) == std::nullopt);
        });

        testCase ("Variables are substituted as whole words", [&]
        {
            const auto info = parse (R"(<Template name="t"><Param id="a+ab+b" name="Sum"/></Template>
                                        <Group template="t" values="a=1;ab=20;b=300"/>)");

            expect (paramName (*info, 321) == String ("Sum"));
        });

        testCase ("A variable is substituted once when its value contains its name", [&]
        {
            const auto info = parse (R"(<Template name="t"><Param id="5+1" name="Sum"/></Template>
                                        <Group template="t" values="5=5"/>
                                        <Group template="t" values="5=-5"/>)");

            expect (paramName (*info, 6) == String ("Sum"));
            expect (paramName (*info, -4) == String ("Sum"));
        });

        testCase ("Value types are found by name", [&]
        {
            const auto info = parse (R"(<ValueType name="wave"><Entry name="Sine"/><Entry name="Saw"/></ValueType>
                                        <ValueType name="wave"><Entry name="Square"/></ValueType>
                                        <ValueType name="range">
                                          <Entry name="Low" value="[0, 0.25["/>
                                          <Entry name="High" value="[0.25, 1]"/>
                                        </ValueType>)");

            expect (info->getValueType ("missing") == nullptr);

            const auto* wave = info->getValueType ("wave");
            const auto* range = info->getValueType ("range");
            expect (wave != nullptr && range != nullptr);

            if (wave == nullptr || range == nullptr)
                return;

            expectEquals (wave->entries.size(), 2);
            expectEquals (wave->entries[0]->name, String ("Sine"));
            expect (wave->entries[1]->range.contains (0.5f));

            expectEquals (range->entries.size(), 2);
            expect (! range->entries[0]->range.contains (0.25f));
            expect (range->entries[1]->range.contains (0.25f));
        });

        testCase ("Template expansion is limited", [&]
        {
            const auto numTerms = 20'000;
            const auto numUses = 1'000;
            const auto expression = String::repeatedString ("1+", numTerms - 1) + "1";

            const auto info = parse ("<Template name=\"big\"><Param id=\"" + expression + "\" name=\"Big\"/></Template>"
                                     + String::repeatedString ("<Group template=\"big\"/>", numUses)
                                     + R"(<Template name="small"><Param id="1" name="Small"/></Template>
                                          <Group template="small"/>
                                          <Param id="2" name="Plain"/>)");

            expect (paramName (*info, numTerms) == String ("Big"));
            expect (paramName (*info, 1) == std::nullopt);
            expect (paramName (*info, 2) == String ("Plain"));
        });
    }

private:
    static std::unique_ptr<VSTXMLInfo> parse (const String& content)
    {
        const auto xml = parseXML ("<VSTParametersStructure>" + content + "</VSTParametersStructure>");
        return VSTXMLInfo::createFor (xml != nullptr ? *xml : XmlElement ("VSTParametersStructure"));
    }

    static std::optional<String> paramName (const VSTXMLInfo& info, int paramID)
    {
        if (const auto* param = info.getParamForID (paramID))
            return param->name;

        return {};
    }
};

static VSTXMLInfoTests vstXmlInfoTests;

#endif

} // namespace juce

#endif
