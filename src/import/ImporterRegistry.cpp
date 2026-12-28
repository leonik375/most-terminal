#include "ImporterRegistry.h"
#include "AsbruImporter.h"

const QList<IImporter *> &allImporters()
{
    static AsbruImporter asbru;
    static QList<IImporter *> list{&asbru};
    return list;
}
