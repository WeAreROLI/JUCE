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

inline uint16 readUnalignedLittleEndianShort (const void* buffer)
{
    auto data = readUnaligned<uint16> (buffer);
    return ByteOrder::littleEndianShort (&data);
}

inline uint32 readUnalignedLittleEndianInt (const void* buffer)
{
    auto data = readUnaligned<uint32> (buffer);
    return ByteOrder::littleEndianInt (&data);
}

struct ZipFile::ZipEntryHolder
{
    ZipEntryHolder (const char* buffer, int fileNameLen)
    {
        isCompressed           = readUnalignedLittleEndianShort (buffer + 10) != 0;
        entry.fileTime         = parseFileTime (readUnalignedLittleEndianShort (buffer + 12),
                                                readUnalignedLittleEndianShort (buffer + 14));
        compressedSize         = (int64) readUnalignedLittleEndianInt (buffer + 20);
        entry.uncompressedSize = (int64) readUnalignedLittleEndianInt (buffer + 24);
        streamOffset           = (int64) readUnalignedLittleEndianInt (buffer + 42);

        entry.externalFileAttributes = readUnalignedLittleEndianInt (buffer + 38);
        auto fileType = (entry.externalFileAttributes >> 28) & 0xf;
        entry.isSymbolicLink = (fileType == 0xA);

        entry.filename = String::fromUTF8 (buffer + 46, fileNameLen);
    }

    static Time parseFileTime (uint32 time, uint32 date) noexcept
    {
        auto year      = (int) (1980 + (date >> 9));
        auto month     = (int) (((date >> 5) & 15) - 1);
        auto day       = (int) (date & 31);
        auto hours     = (int) time >> 11;
        auto minutes   = (int) ((time >> 5) & 63);
        auto seconds   = (int) ((time & 31) * 2);

        return { year, month, day, hours, minutes, seconds };
    }

    ZipEntry entry;
    int64 streamOffset, compressedSize;
    bool isCompressed;
};

//==============================================================================
static int64 findCentralDirectoryFileHeader (InputStream& input, int& numEntries)
{
    BufferedInputStream in (input, 8192);

    in.setPosition (in.getTotalLength());
    auto pos = in.getPosition();
    auto lowestPos = jmax ((int64) 0, pos - 1048576);
    char buffer[32] = {};

    while (pos > lowestPos)
    {
        in.setPosition (pos - 22);
        pos = in.getPosition();
        memcpy (buffer + 22, buffer, 4);

        if (in.read (buffer, 22) != 22)
            return 0;

        for (int i = 0; i < 22; ++i)
        {
            if (readUnalignedLittleEndianInt (buffer + i) == 0x06054b50)
            {
                in.setPosition (pos + i);
                in.read (buffer, 22);
                numEntries = readUnalignedLittleEndianShort (buffer + 10);
                auto offset = (int64) readUnalignedLittleEndianInt (buffer + 16);

                if (offset >= 4)
                {
                    in.setPosition (offset);

                    // This is a workaround for some zip files which seem to contain the
                    // wrong offset for the central directory - instead of including the
                    // header, they point to the byte immediately after it.
                    if (in.readInt() != 0x02014b50)
                    {
                        in.setPosition (offset - 4);

                        if (in.readInt() == 0x02014b50)
                            offset -= 4;
                    }
                }

                return offset;
            }
        }
    }

    return 0;
}

// A file that couldn't be resolved isn't known to be anywhere
static bool isSameOrChildOf (const File& resolvedFile, const File& resolvedRoot)
{
    return resolvedFile != File() && (resolvedFile == resolvedRoot || resolvedFile.isAChildOf (resolvedRoot));
}

static bool symbolicLinkStaysInside (const File& resolvedRoot, const File& resolvedParent, const String& target)
{
    if (resolvedParent == File() || target.isEmpty() || File::isAbsolutePath (target))
        return false;

    // A ".." is only accepted if it does not follow a named component, which another entry could
    // have made a symbolic link
    auto seenNamedComponent = false;

    for (const auto& component : StringArray::fromTokens (target, File::getSeparatorString(), {}))
    {
        if (component == "..")
        {
            if (seenNamedComponent)
                return false;
        }
        else if (component.isNotEmpty() && component != ".")
        {
            seenNamedComponent = true;
        }
    }

    // The parent has no symbolic links left in it, so a leading ".." leads to the directory above
    return isSameOrChildOf (resolvedParent.getChildFile (target), resolvedRoot);
}

static Result copyEntryData (InputStream& in, OutputStream& out, int64 declaredSize, const String& entryPath)
{
    out.writeFromInputStream (in, declaredSize);

    char extra = 0;

    if (0 < in.read (&extra, 1))
        return Result::fail ("Entry " + entryPath + " holds more data than the archive's central directory declares");

    return Result::ok();
}

//==============================================================================
struct ZipFile::ZipInputStream final : public InputStream
{
    ZipInputStream (ZipFile& zf, const ZipFile::ZipEntryHolder& zei)
        : file (zf),
          zipEntryHolder (zei),
          inputStream (zf.inputStream)
    {
        if (zf.inputSource != nullptr)
        {
            streamToDelete.reset (file.inputSource->createInputStream());
            inputStream = streamToDelete.get();
        }
        else
        {
           #if JUCE_DEBUG
            zf.streamCounter.numOpenStreams++;
           #endif
        }

        char buffer[30];

        if (inputStream != nullptr
             && inputStream->setPosition (zei.streamOffset)
             && inputStream->read (buffer, 30) == 30
             && ByteOrder::littleEndianInt (buffer) == 0x04034b50)
        {
            headerSize = 30 + ByteOrder::littleEndianShort (buffer + 26)
                            + ByteOrder::littleEndianShort (buffer + 28);
        }
    }

    ~ZipInputStream() override
    {
       #if JUCE_DEBUG
        if (inputStream != nullptr && inputStream == file.inputStream)
            file.streamCounter.numOpenStreams--;
       #endif
    }

    int64 getTotalLength() override
    {
        return zipEntryHolder.compressedSize;
    }

    int read (void* buffer, int howMany) override
    {
        if (headerSize <= 0)
            return 0;

        howMany = (int) jmin ((int64) howMany, zipEntryHolder.compressedSize - pos);

        if (inputStream == nullptr)
            return 0;

        int num;

        if (inputStream == file.inputStream)
        {
            const ScopedLock sl (file.lock);
            inputStream->setPosition (pos + zipEntryHolder.streamOffset + headerSize);
            num = inputStream->read (buffer, howMany);
        }
        else
        {
            inputStream->setPosition (pos + zipEntryHolder.streamOffset + headerSize);
            num = inputStream->read (buffer, howMany);
        }

        pos += num;
        return num;
    }

    bool isExhausted() override
    {
        return headerSize <= 0 || pos >= zipEntryHolder.compressedSize;
    }

    int64 getPosition() override
    {
        return pos;
    }

    bool setPosition (int64 newPos) override
    {
        pos = jlimit ((int64) 0, zipEntryHolder.compressedSize, newPos);
        return true;
    }

private:
    ZipFile& file;
    ZipEntryHolder zipEntryHolder;
    int64 pos = 0;
    int headerSize = 0;
    InputStream* inputStream;
    std::unique_ptr<InputStream> streamToDelete;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ZipInputStream)
};


//==============================================================================
ZipFile::ZipFile (OptionalScopedPointer<InputStream> stream)
    : inputStream (stream.get())
{
    if (stream.willDeleteObject())
    {
        streamToDelete.reset (inputStream);
        stream.release();
    }

    init();
}

ZipFile::ZipFile (std::unique_ptr<InputStream> stream)
    : ZipFile (OptionalScopedPointer<InputStream> (std::move (stream)))
{
}

ZipFile::ZipFile (InputStream* stream, bool deleteStreamWhenDestroyed)
   : ZipFile (OptionalScopedPointer<InputStream> (stream, deleteStreamWhenDestroyed))
{
}

ZipFile::ZipFile (InputStream& stream)
    : ZipFile (OptionalScopedPointer<InputStream> (stream))
{
}

ZipFile::ZipFile (const File& file)
    : inputSource (new FileInputSource (file))
{
    init();
}

ZipFile::ZipFile (std::unique_ptr<InputSource> source)
    : inputSource (std::move (source))
{
    init();
}

ZipFile::ZipFile (InputSource* source)
    : ZipFile (rawToUniquePtr (source))
{
}

ZipFile::~ZipFile()
{
    entries.clear();
}

#if JUCE_DEBUG
ZipFile::OpenStreamCounter::~OpenStreamCounter()
{
    /* If you hit this assertion, it means you've created a stream to read one of the items in the
       zipfile, but you've forgotten to delete that stream object before deleting the file.
       Streams can't be kept open after the file is deleted because they need to share the input
       stream that is managed by the ZipFile object.
    */
    jassert (numOpenStreams == 0);
}
#endif

//==============================================================================
int ZipFile::getNumEntries() const noexcept
{
    return entries.size();
}

const ZipFile::ZipEntry* ZipFile::getEntry (const int index) const noexcept
{
    if (auto* zei = entries[index])
        return &(zei->entry);

    return nullptr;
}

int ZipFile::getIndexOfFileName (const String& fileName, bool ignoreCase) const noexcept
{
    for (int i = 0; i < entries.size(); ++i)
    {
        auto& entryFilename = entries.getUnchecked (i)->entry.filename;

        if (ignoreCase ? entryFilename.equalsIgnoreCase (fileName)
                       : entryFilename == fileName)
            return i;
    }

    return -1;
}

const ZipFile::ZipEntry* ZipFile::getEntry (const String& fileName, bool ignoreCase) const noexcept
{
    return getEntry (getIndexOfFileName (fileName, ignoreCase));
}

InputStream* ZipFile::createStreamForEntry (const int index)
{
    InputStream* stream = nullptr;

    if (auto* zei = entries[index])
    {
        stream = new ZipInputStream (*this, *zei);

        if (zei->isCompressed)
        {
            stream = new GZIPDecompressorInputStream (stream, true,
                                                      GZIPDecompressorInputStream::deflateFormat,
                                                      zei->entry.uncompressedSize);

            // much faster to unzip in big blocks using a buffer
            stream = new BufferedInputStream (stream, 32768, true);
        }
    }

    return stream;
}

InputStream* ZipFile::createStreamForEntry (const ZipEntry& entry)
{
    for (int i = 0; i < entries.size(); ++i)
        if (&entries.getUnchecked (i)->entry == &entry)
            return createStreamForEntry (i);

    return nullptr;
}

void ZipFile::sortEntriesByFilename()
{
    std::sort (entries.begin(), entries.end(),
               [] (const ZipEntryHolder* e1, const ZipEntryHolder* e2) { return e1->entry.filename < e2->entry.filename; });
}

//==============================================================================
void ZipFile::init()
{
    std::unique_ptr<InputStream> toDelete;
    InputStream* in = inputStream;

    if (inputSource != nullptr)
    {
        in = inputSource->createInputStream();
        toDelete.reset (in);
    }

    if (in != nullptr)
    {
        int numEntries = 0;
        auto centralDirectoryPos = findCentralDirectoryFileHeader (*in, numEntries);

        if (centralDirectoryPos >= 0 && centralDirectoryPos < in->getTotalLength())
        {
            auto size = (size_t) (in->getTotalLength() - centralDirectoryPos);

            in->setPosition (centralDirectoryPos);
            MemoryBlock headerData;

            if (in->readIntoMemoryBlock (headerData, (ssize_t) size) == size)
            {
                size_t pos = 0;

                for (int i = 0; i < numEntries; ++i)
                {
                    if (pos + 46 > size)
                        break;

                    auto* buffer = static_cast<const char*> (headerData.getData()) + pos;
                    auto fileNameLen = readUnalignedLittleEndianShort (buffer + 28u);

                    if (pos + 46 + fileNameLen > size)
                        break;

                    entries.add (new ZipEntryHolder (buffer, fileNameLen));

                    pos += 46u + fileNameLen
                            + readUnalignedLittleEndianShort (buffer + 30u)
                            + readUnalignedLittleEndianShort (buffer + 32u);
                }
            }
        }
    }
}

Result ZipFile::uncompressTo (const File& targetDirectory,
                              const bool shouldOverwriteFiles)
{
    for (int i = 0; i < entries.size(); ++i)
    {
        auto result = uncompressEntry (i, targetDirectory, shouldOverwriteFiles);

        if (result.failed())
            return result;
    }

    return Result::ok();
}

Result ZipFile::uncompressEntry (int index, const File& targetDirectory, bool shouldOverwriteFiles)
{
    return uncompressEntry (index,
                            targetDirectory,
                            shouldOverwriteFiles ? OverwriteFiles::yes : OverwriteFiles::no,
                            FollowSymlinks::no);
}

Result ZipFile::uncompressEntry (int index, const File& targetDirectory, OverwriteFiles overwriteFiles, FollowSymlinks followSymlinks)
{
    auto* zei = entries.getUnchecked (index);

   #if JUCE_WINDOWS
    auto entryPath = zei->entry.filename;
   #else
    auto entryPath = zei->entry.filename.replaceCharacter ('\\', '/');
   #endif

    if (entryPath.isEmpty())
        return Result::ok();

    auto targetFile = targetDirectory.getChildFile (entryPath);

    if (! targetFile.isAChildOf (targetDirectory))
        return Result::fail ("Entry " + entryPath + " is outside the target directory");

    // A symbolic link below the target directory could lead anywhere
    const auto resolvedDirectory = targetDirectory.withSymbolicLinksResolved();
    const auto resolvedParent = targetFile.getParentDirectory().withSymbolicLinksResolved();

    if (followSymlinks == FollowSymlinks::no && ! isSameOrChildOf (resolvedParent, resolvedDirectory))
        return Result::fail ("Parent directory leads outside the target directory for target file: " + targetFile.getFullPathName());

    if (entryPath.endsWithChar ('/') || entryPath.endsWithChar ('\\'))
        return targetFile.createDirectory(); // (entry is a directory, not a file)

    std::unique_ptr<InputStream> in (createStreamForEntry (index));

    if (in == nullptr)
        return Result::fail ("Failed to open the zip file for reading");

    // A symbolic link that points at nothing doesn't count as existing, but writing to it would
    // create the file that it points at
    if (targetFile.exists() || targetFile.isSymbolicLink())
    {
        if (overwriteFiles == OverwriteFiles::no)
            return Result::ok();

        if (! targetFile.deleteFile())
            return Result::fail ("Failed to write to target file: " + targetFile.getFullPathName());
    }

    if (! targetFile.getParentDirectory().createDirectory())
        return Result::fail ("Failed to create target folder: " + targetFile.getParentDirectory().getFullPathName());

    if (zei->entry.isSymbolicLink)
    {
        MemoryOutputStream linkText;

        if (const auto result = copyEntryData (*in, linkText, zei->entry.uncompressedSize, entryPath); result.failed())
            return result;

        const auto linkTarget = linkText.toString().replaceCharacter (L'/', File::getSeparatorChar());

        if (! symbolicLinkStaysInside (resolvedDirectory, resolvedParent, linkTarget))
            return Result::fail ("Symbolic link " + entryPath + " points outside the target directory");

        if (! File::createSymbolicLink (targetFile, linkTarget, true))
            return Result::fail ("Failed to create symbolic link: " + linkTarget);
    }
    else
    {
        const auto writeResult = std::invoke ([&]
        {
            FileOutputStream out (targetFile);

            if (out.failedToOpen())
                return Result::fail ("Failed to write to target file: " + targetFile.getFullPathName());

            if (const auto result = copyEntryData (*in, out, zei->entry.uncompressedSize, entryPath); result.failed())
                return result;

            out.flush();
            return out.getStatus();
        });

        if (writeResult.failed())
        {
            targetFile.deleteFile();
            return writeResult;
        }
    }

    targetFile.setCreationTime (zei->entry.fileTime);
    targetFile.setLastModificationTime (zei->entry.fileTime);
    targetFile.setLastAccessTime (zei->entry.fileTime);

    return Result::ok();
}


//==============================================================================
struct ZipFile::Builder::Item
{
    Item (const File& f,
          std::unique_ptr<InputStream> s,
          int compression,
          const String& storedPath,
          Time time)
        : file (f),
          stream (std::move (s)),
          storedPathname (storedPath),
          fileTime (time),
          compressionLevel (compression)
    {
        symbolicLink = (file.exists() && file.isSymbolicLink());
    }

    bool writeData (OutputStream& target, const int64 overallStartPosition)
    {
        MemoryOutputStream compressedData ((size_t) file.getSize());

        if (symbolicLink)
        {
            auto relativePath = file.getNativeLinkedTarget().replaceCharacter (File::getSeparatorChar(), L'/');

            uncompressedSize = relativePath.length();

            checksum = crc32 (0, (uint8_t*) relativePath.toRawUTF8(), (unsigned int) uncompressedSize);
            compressedData << relativePath;
        }
        else if (compressionLevel > 0)
        {
            GZIPCompressorOutputStream compressor (compressedData, compressionLevel,
                                                   GZIPCompressorOutputStream::windowBitsRaw);
            if (! writeSource (compressor))
                return false;
        }
        else
        {
            if (! writeSource (compressedData))
                return false;
        }

        compressedSize = (int64) compressedData.getDataSize();
        headerStart = target.getPosition() - overallStartPosition;

        target.writeInt (0x04034b50);
        writeFlagsAndSizes (target);
        target << storedPathname
               << compressedData;

        return true;
    }

    bool writeDirectoryEntry (OutputStream& target)
    {
        target.writeInt (0x02014b50);
        target.writeShort (symbolicLink ? 0x0314 : 0x0014);
        writeFlagsAndSizes (target);
        target.writeShort (0); // comment length
        target.writeShort (0); // start disk num
        target.writeShort (0); // internal attributes
        target.writeInt ((int) (symbolicLink ? 0xA1ED0000 : 0)); // external attributes
        target.writeInt ((int) (uint32) headerStart);
        target << storedPathname;

        return true;
    }

private:
    const File file;
    std::unique_ptr<InputStream> stream;
    String storedPathname;
    Time fileTime;
    int64 compressedSize = 0, uncompressedSize = 0, headerStart = 0;
    int compressionLevel = 0;
    unsigned long checksum = 0;
    bool symbolicLink = false;

    static void writeTimeAndDate (OutputStream& target, Time t)
    {
        target.writeShort ((short) ((t.getSeconds() / 2) + (t.getMinutes() << 5) + (t.getHours() << 11)));
        target.writeShort ((short) (t.getDayOfMonth() + ((t.getMonth() + 1) << 5) + ((t.getYear() - 1980) << 9)));
    }

    bool writeSource (OutputStream& target)
    {
        if (stream == nullptr)
        {
            stream = file.createInputStream();

            if (stream == nullptr)
                return false;
        }

        checksum = 0;
        uncompressedSize = 0;
        const int bufferSize = 4096;
        HeapBlock<unsigned char> buffer (bufferSize);

        while (! stream->isExhausted())
        {
            auto bytesRead = stream->read (buffer, bufferSize);

            if (bytesRead < 0)
                return false;

            checksum = crc32 (checksum, buffer, (unsigned int) bytesRead);
            target.write (buffer, (size_t) bytesRead);
            uncompressedSize += bytesRead;
        }

        stream.reset();
        return true;
    }

    void writeFlagsAndSizes (OutputStream& target) const
    {
        target.writeShort (10); // version needed
        target.writeShort ((short) (1 << 11)); // this flag indicates UTF-8 filename encoding
        target.writeShort ((! symbolicLink && compressionLevel > 0) ? (short) 8 : (short) 0); //symlink target path is not compressed
        writeTimeAndDate (target, fileTime);
        target.writeInt ((int) checksum);
        target.writeInt ((int) (uint32) compressedSize);
        target.writeInt ((int) (uint32) uncompressedSize);
        target.writeShort (static_cast<short> (storedPathname.toUTF8().sizeInBytes() - 1));
        target.writeShort (0); // extra field length
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Item)
};

//==============================================================================
ZipFile::Builder::Builder() {}
ZipFile::Builder::~Builder() {}

void ZipFile::Builder::addFile (const File& file, int compression, const String& path)
{
    items.add (new Item (file, nullptr, compression,
                         path.isEmpty() ? file.getFileName() : path,
                         file.getLastModificationTime()));
}

void ZipFile::Builder::addEntry (std::unique_ptr<InputStream> stream,
                                 int compression,
                                 const String& path,
                                 Time time)
{
    jassert (stream != nullptr); // must not be null!
    jassert (path.isNotEmpty());
    items.add (new Item ({}, std::move (stream), compression, path, time));
}

void ZipFile::Builder::addEntry (InputStream* stream, int compression, const String& path, Time time)
{
    addEntry (rawToUniquePtr (stream), compression, path, time);
}

bool ZipFile::Builder::writeToStream (OutputStream& target, double* const progress) const
{
    auto fileStart = target.getPosition();

    for (int i = 0; i < items.size(); ++i)
    {
        if (progress != nullptr)
            *progress = (i + 0.5) / items.size();

        if (! items.getUnchecked (i)->writeData (target, fileStart))
            return false;
    }

    auto directoryStart = target.getPosition();

    for (auto* item : items)
        if (! item->writeDirectoryEntry (target))
            return false;

    auto directoryEnd = target.getPosition();

    target.writeInt (0x06054b50);
    target.writeShort (0);
    target.writeShort (0);
    target.writeShort ((short) items.size());
    target.writeShort ((short) items.size());
    target.writeInt ((int) (directoryEnd - directoryStart));
    target.writeInt ((int) (directoryStart - fileStart));
    target.writeShort (0);

    if (progress != nullptr)
        *progress = 1.0;

    return true;
}


//==============================================================================
//==============================================================================
#if JUCE_UNIT_TESTS

struct ZIPTests final : public UnitTest
{
    ZIPTests()
        : UnitTest ("ZIP", UnitTestCategories::compression)
    {}

    static MemoryBlock createZipMemoryBlock (const StringArray& entryNames)
    {
        ZipFile::Builder builder;
        HashMap<String, MemoryBlock> blocks;

        for (auto& entryName : entryNames)
        {
            auto& block = blocks.getReference (entryName);
            MemoryOutputStream mo (block, false);
            mo << entryName;
            mo.flush();
            builder.addEntry (std::make_unique<MemoryInputStream> (block, false),
                              9,
                              entryName,
                              Time::getCurrentTime());
        }

        MemoryBlock data;
        MemoryOutputStream mo (data, false);
        builder.writeToStream (mo, nullptr);

        return data;
    }

    void runZipSlipTest()
    {
        const std::map<String, bool> testCases = { { "a",                    true  },
#if JUCE_WINDOWS
                                                   { "C:/b",                 false },
#else
                                                   { "/b",                   false },
#endif
                                                   { "c/d",                  true  },
                                                   { "../e/f",               false },
                                                   { "../../g/h",            false },
                                                   { "i/../j",               true  },
                                                   { "k/l/../",              true  },
                                                   { "m/n/../../",           false },
                                                   { "o/p/../../../",        false } };

        StringArray entryNames;

        for (const auto& tc : testCases)
            entryNames.add (tc.first);

        TemporaryFile tmpDir;
        tmpDir.getFile().createDirectory();
        auto data = createZipMemoryBlock (entryNames);
        MemoryInputStream mi (data, false);
        ZipFile zip (mi);

        for (int i = 0; i < zip.getNumEntries(); ++i)
        {
            const auto result = zip.uncompressEntry (i, tmpDir.getFile());
            const auto caseIt = testCases.find (zip.getEntry (i)->filename);

            if (caseIt != testCases.end())
            {
                expect (result.wasOk() == caseIt->second,
                        zip.getEntry (i)->filename + " was unexpectedly " + (result.wasOk() ? "OK" : "not OK"));
            }
            else
            {
                expect (false);
            }
        }
    }

    void runTest() override
    {
        beginTest ("ZIP");
        {
            StringArray entryNames { "first", "second", "third" };
            auto data = createZipMemoryBlock (entryNames);
            MemoryInputStream mi (data, false);
            ZipFile zip (mi);

            expectEquals (zip.getNumEntries(), entryNames.size());

            for (auto& entryName : entryNames)
            {
                auto* entry = zip.getEntry (entryName);
                std::unique_ptr<InputStream> input (zip.createStreamForEntry (*entry));
                expectEquals (input->readEntireStreamAsString(), entryName);
            }
        }

        beginTest ("ZipSlip");
        runZipSlipTest();

       #if JUCE_MAC || JUCE_LINUX || JUCE_BSD
        beginTest ("Symbolic links");
        {
            TemporaryFile sourceDir, targetDir;
            const auto source = sourceDir.getFile();
            const auto target = targetDir.getFile();
            expect (source.getChildFile ("sub").createDirectory());
            expect (target.createDirectory());

            struct TestCase
            {
                const char* linkPath;
                const char* linkTarget;
                bool shouldBeCreated;
            };

            // The builder only stores a link as a link if its target exists, so these all point at directories.
            const TestCase testCases[] = { { "sibling",         "sub",    true  },
                                           { "sub/up",          "..",     true  },
                                           { "sub/upAndDown",   "../sub", true  },
                                           { "escape",          "..",     false },
                                           { "sub/escape",      "../..",  false },
                                           { "absolute",        "/",      false },
                                           { "throughNamed",    "sub/..", false },
                                           { "toRoot",          ".",      true  },
                                           { "toRoot/x",        "..",     false } };

            ZipFile::Builder builder;

            for (const auto& tc : testCases)
            {
                const auto link = source.getChildFile (tc.linkPath);
                expect (File::createSymbolicLink (link, tc.linkTarget, false));
                builder.addFile (link, 0, tc.linkPath);
            }

            MemoryBlock data;
            MemoryOutputStream mo (data, false);
            expect (builder.writeToStream (mo, nullptr));

            MemoryInputStream mi (data, false);
            ZipFile zip (mi);
            expectEquals (zip.getNumEntries(), (int) std::size (testCases));

            for (const auto& tc : testCases)
            {
                const auto index = zip.getIndexOfFileName (tc.linkPath);
                expect (0 <= index);
                expect (zip.getEntry (index)->isSymbolicLink);

                const auto result = zip.uncompressEntry (index, target);
                expect (result.wasOk() == tc.shouldBeCreated,
                        String (tc.linkPath) + " was unexpectedly " + (result.wasOk() ? "OK" : "not OK"));
                expect (target.getChildFile (tc.linkPath).isSymbolicLink() == tc.shouldBeCreated);
            }

            // When links are followed, the parent of "toRoot/x" is the link "toRoot", so the ".." in its
            // target would leave the target directory even though it resolves lexically to the root.
            TemporaryFile followingDir;
            const auto following = followingDir.getFile();
            expect (following.createDirectory());

            const auto uncompressFollowingLinks = [&] (const char* linkPath)
            {
                return zip.uncompressEntry (zip.getIndexOfFileName (linkPath), following,
                                            ZipFile::OverwriteFiles::yes, ZipFile::FollowSymlinks::yes);
            };

            expect (uncompressFollowingLinks ("toRoot").wasOk());
            expect (uncompressFollowingLinks ("toRoot/x").failed());
            expect (! following.getChildFile ("x").isSymbolicLink());

            // A pre-existing link in the target directory must not cause the file it points at to be
            // deleted when an ordinary entry would overwrite a file through it
            TemporaryFile outsideDir, linkedDir;
            const auto outside = outsideDir.getFile();
            const auto linked = linkedDir.getFile();
            expect (outside.createDirectory());
            expect (linked.createDirectory());
            expect (File::createSymbolicLink (linked.getChildFile ("link"), outside.getFullPathName(), false));

            const auto victim = outside.getChildFile ("victim.txt");
            const String victimContent ("victim");
            expect (victim.replaceWithText (victimContent));

            const auto victimData = createZipMemoryBlock ({ "link/" + victim.getFileName() });
            MemoryInputStream victimStream (victimData, false);
            ZipFile victimZip (victimStream);
            expectEquals (victimZip.getNumEntries(), 1);
            expect (victimZip.uncompressEntry (0, linked, ZipFile::OverwriteFiles::yes, ZipFile::FollowSymlinks::no).failed());
            expectEquals (victim.loadFileAsString(), victimContent);

            // Nor may a directory entry create a directory through the link, unless links are followed
            const auto directory = outside.getChildFile ("directory");
            const auto directoryData = createZipMemoryBlock ({ "link/" + directory.getFileName() + "/" });
            MemoryInputStream directoryStream (directoryData, false);
            ZipFile directoryZip (directoryStream);
            expectEquals (directoryZip.getNumEntries(), 1);
            expect (directoryZip.uncompressTo (linked).failed());
            expect (! directory.exists());
            expect (directoryZip.uncompressEntry (0, linked, ZipFile::OverwriteFiles::no, ZipFile::FollowSymlinks::yes).wasOk());
            expect (directory.isDirectory());

            // Nor may an entry create the file that a link points at, even when links are followed
            const auto created = outside.getChildFile ("created.txt");
            const auto dangling = linked.getChildFile ("dangling.txt");
            expect (File::createSymbolicLink (dangling, created.getFullPathName(), false));

            const auto danglingData = createZipMemoryBlock ({ dangling.getFileName() });
            MemoryInputStream danglingStream (danglingData, false);
            ZipFile danglingZip (danglingStream);
            expectEquals (danglingZip.getNumEntries(), 1);
            expect (danglingZip.uncompressEntry (0, linked, ZipFile::OverwriteFiles::no, ZipFile::FollowSymlinks::yes).wasOk());
            expect (dangling.isSymbolicLink());
            expect (danglingZip.uncompressEntry (0, linked, ZipFile::OverwriteFiles::yes, ZipFile::FollowSymlinks::yes).wasOk());
            expect (dangling.existsAsFile() && ! dangling.isSymbolicLink());
            expect (! created.exists());

            expect (outside.deleteRecursively());
            expect (linked.deleteRecursively());

            expect (source.deleteRecursively());
            expect (target.deleteRecursively());
            expect (following.deleteRecursively());
        }
       #endif

        beginTest ("Oversized entries");
        {
            const String content ("0123456789");

            for (const auto compressionLevel : { 0, 9 })
            {
                for (const auto declaredSize : { (uint32) content.length(), (uint32) content.length() / 2 })
                {
                    ZipFile::Builder builder;
                    builder.addEntry (std::make_unique<MemoryInputStream> (content.toRawUTF8(), content.getNumBytesAsUTF8(), true),
                                      compressionLevel,
                                      "entry",
                                      Time::getCurrentTime());

                    MemoryBlock data;
                    MemoryOutputStream mo (data, false);
                    expect (builder.writeToStream (mo, nullptr));
                    mo.flush();

                    // The end of central directory record holds the directory's offset, and the first
                    // directory entry holds the uncompressed size that uncompressEntry() trusts.
                    auto* bytes = static_cast<uint8*> (data.getData());
                    auto* endOfCentralDirectory = bytes + data.getSize() - 22;
                    expect (ByteOrder::littleEndianInt (endOfCentralDirectory) == 0x06054b50);
                    auto* directoryEntry = bytes + ByteOrder::littleEndianInt (endOfCentralDirectory + 16);
                    expect (ByteOrder::littleEndianInt (directoryEntry) == 0x02014b50);
                    writeUnaligned (directoryEntry + 24, ByteOrder::swapIfBigEndian (declaredSize));

                    MemoryInputStream mi (data, false);
                    ZipFile zip (mi);
                    expectEquals (zip.getNumEntries(), 1);
                    expectEquals (zip.getEntry (0)->uncompressedSize, (int64) declaredSize);

                    TemporaryFile tmpDir;
                    expect (tmpDir.getFile().createDirectory());

                    const auto sizeIsCorrect = declaredSize == (uint32) content.length();
                    const auto extracted = tmpDir.getFile().getChildFile ("entry");
                    expect (zip.uncompressEntry (0, tmpDir.getFile()).wasOk() == sizeIsCorrect,
                            "compression level " + String (compressionLevel) + ", declared size " + String (declaredSize));
                    expect (extracted.exists() == sizeIsCorrect);

                    if (sizeIsCorrect)
                        expectEquals (extracted.loadFileAsString(), content);

                    expect (tmpDir.getFile().deleteRecursively());
                }
            }
        }
    }
};

static ZIPTests zipTests;

#endif

} // namespace juce
