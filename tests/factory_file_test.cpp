#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
#include "FactoryFile.h"
#include "Err.h"

using namespace jobshop;

namespace {
    int failures = 0;

    void expect(bool ok, const char *what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << std::endl;
            failures++;
        }
    }

    // 3 machines, 4 operation types, asymmetric setup times with distinct values per machine
    FactoryData makeFactory() {
        FactoryData F;
        F.numM = 3;
        F.numO = 4;
        F.OMtime = {{5, 0, 7}, {0, 3, 0}, {2, 4, 6}, {0, 0, 9}};
        F.setupTimes.assign(3, std::vector<std::vector<int> >(4, std::vector<int>(4, 0)));
        for (int m = 0; m < 3; m++)
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++)
                    if (i != j) F.setupTimes[m][i][j] = 100 * m + 10 * i + j;
        return F;
    }

    std::vector<std::pair<int, int> > alternatives(const FactoryData &F, int o) {
        std::vector<std::pair<int, int> > Alts;
        for (int m = 0; m < F.numM; m++)
            if (F.OMtime[o][m] > 0) Alts.emplace_back(m, F.OMtime[o][m]);
        return Alts;
    }
}

int main() {
    auto path = (std::filesystem::temp_directory_path() / ("factory_file_test_" + std::to_string(getpid())))
                / FACTORY_FILE_NAME;
    const FactoryData F = makeFactory();

    // Round trip: the type map built from the file keeps the file's type order
    writeFactoryFile(path.string(), F);
    auto C = readFactoryFile(path.string());
    TOperationsTypesMap Map;
    addFactoryTypes(C, Map);
    auto R = buildFactoryData(C, Map);
    expect(Map.size() == 4, "all types added to the map");
    for (int o = 0; o < 4; o++) expect(Map.at(alternatives(F, o)) == o, "type IDs follow the file order");
    expect(R->numM == 3 && R->numO == 4, "dimensions");
    expect(R->OMtime == F.OMtime, "processing times round trip");
    expect(R->setupTimes == F.setupTimes, "setup times round trip");

    // Translation to a map with different IDs (e.g. loaded with a trained network)
    TOperationsTypesMap Permuted;
    for (int o = 0; o < 4; o++) Permuted[alternatives(F, o)] = 3 - o;
    auto P = buildFactoryData(C, Permuted);
    bool translated = true;
    for (int m = 0; m < 3; m++)
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                translated &= P->setupTimes[m][3 - i][3 - j] == F.setupTimes[m][i][j];
    expect(translated, "setup times translated to runtime type IDs");
    for (int o = 0; o < 4; o++) expect(P->OMtime[3 - o] == F.OMtime[o], "processing times translated");

    // Factory without setup times
    FactoryData NoSetup = F;
    NoSetup.setupTimes.clear();
    writeFactoryFile(path.string(), NoSetup);
    auto CN = readFactoryFile(path.string());
    expect(CN.setupTimes.empty() && buildFactoryData(CN, Map)->setupTimes.empty(), "no SDST section -> no setups");

    // Truncated SDST section is rejected
    writeFactoryFile(path.string(), F);
    {
        std::ifstream ifs(path);
        std::string all((std::istreambuf_iterator<char>(ifs)), {});
        std::ofstream(path) << all.substr(0, all.size() - 20);
    }
    bool thrown = false;
    std::cerr.setstate(std::ios::failbit); // silence the expected error message
    try { readFactoryFile(path.string()); } catch (const chof::Err &) { thrown = true; }
    std::cerr.clear();
    expect(thrown, "truncated file rejected");

    std::filesystem::remove_all(path.parent_path());
    if (failures == 0) std::cout << "factory-file-test: all passed" << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
