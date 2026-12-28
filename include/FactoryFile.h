#pragma once
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "JobshopData.h"

namespace jobshop {
    using namespace std;

    /**
     * @brief Mapping between operation signatures (list of (machine, processing time) alternatives) and runtime
     * operation type IDs.
     */
    typedef map<vector<pair<int, int> >, int> TOperationsTypesMap;

    /// @brief Name of the factory file stored next to the .fjs instances of a dataset directory.
    inline constexpr const char *FACTORY_FILE_NAME = "factory.txt";

    /**
     * @brief Raw contents of a factory file, indexed by the file's own operation type IDs.
     */
    struct FactoryFileContents {
        int numM = 0; ///< Number of machines.
        /// @brief Alternatives of every file type ID: (machine, processing time), machines 0-based, ascending.
        vector<vector<pair<int, int> > > Types;
        /// @brief Setup times [Machine][FromFileType][ToFileType]; empty if the file has no SDST section.
        vector<vector<vector<int> > > setupTimes;
    };

    /**
     * @brief Writes the factory description (machines, operation types, setup times) to a factory file.
     *
     * Format (machines in OPTYPES lines are 1-based and listed in ascending order, as in .fjs instance files):
     * @code
     * FACTORY 1
     * MACHINES <numM>
     * OPTYPES <numO>
     * <numAlternatives> <machine> <time> ...      (one line per operation type)
     * SDST                                        (optional section)
     * Machine 0
     * <numO values>                               (numO rows: from type -> to type)
     * ...
     * @endcode
     * @param path Output file path (parent directories are created).
     * @param F Factory data to write; its type IDs become the file type IDs.
     */
    void writeFactoryFile(const string &path, const FactoryData &F);

    /**
     * @brief Parses a factory file.
     * @param path Factory file path.
     * @return File contents indexed by file type IDs.
     * @throws chof::Err if the file is missing or malformed.
     */
    FactoryFileContents readFactoryFile(const string &path);

    /**
     * @brief Adds the file's operation types to the map in file order (existing entries keep their IDs).
     * @param C Parsed factory file.
     * @param Map Type map to extend; new types get IDs Map.size(), Map.size() + 1, ...
     */
    void addFactoryTypes(const FactoryFileContents &C, TOperationsTypesMap &Map);

    /**
     * @brief Builds runtime factory data, translating file type IDs to the IDs of the given map.
     * File types missing from the map are ignored.
     * @param C Parsed factory file.
     * @param Map Runtime type map (built by addFactoryTypes or loaded with a trained network).
     * @return Shared, read-only factory data with numO = Map.size().
     */
    shared_ptr<const FactoryData> buildFactoryData(const FactoryFileContents &C, const TOperationsTypesMap &Map);
}
