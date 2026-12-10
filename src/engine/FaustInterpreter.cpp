#include "FaustInterpreter.h"
#ifdef NYXMAP_FAUST_COMPILER
#include <QCoreApplication>
#include <QFile>
#endif

std::unique_ptr<pxs::faust::Processor> compileFaustProgram(const QString &source, const QString &directory, int rate,
                                                           QString *error)
{
#ifdef NYXMAP_FAUST_COMPILER
    // the application's own copy first, then the one found at build time
    const pxs::faust::CompilerOptions options{
        {QFile::encodeName(QCoreApplication::applicationDirPath() + "/faust").toStdString(), NYXMAP_FAUST_LIBRARY_FILE,
         "faust"},
        NYXMAP_FAUST_LIBRARY_PATH};
    std::string message;
    auto program = pxs::faust::compileProgram(source.toStdString(), directory.toStdString(), rate, options, &message);
    if (!program && error)
        *error = QString::fromStdString(message);
    return program;
#else
    Q_UNUSED(source);
    Q_UNUSED(directory);
    Q_UNUSED(rate);
    if (error)
        *error = "This build has no libfaust interpreter; built-in audio instruments remain available";
    return {};
#endif
}
