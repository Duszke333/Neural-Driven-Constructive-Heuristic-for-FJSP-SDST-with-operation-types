#include "FactoryFile.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include "Err.h"

namespace jobshop {
    namespace {
        // Next non-empty line, false at end of file
        bool nextLine(istream &is, string &line) {
            while (getline(is, line)) {
                if (line.find_first_not_of(" \t\r\n") != string::npos) return true;
            }
            return false;
        }

        // Reads "<keyword> <value>" and returns the value
        int readKeyword(istream &is, const string &keyword, const string &path) {
            string line, word;
            int value;
            if (!nextLine(is, line)) ERROR("Unexpected end of factory file " + path + " (expected " + keyword + ")");
            istringstream iss(line);
            if (!(iss >> word >> value) || word != keyword) {
                ERROR("Malformed factory file " + path + ": expected '" + keyword + " <n>', got '" + line + "'");
            }
            return value;
        }
    }

    void writeFactoryFile(const string &path, const FactoryData &F) {
        auto parent = filesystem::path(path).parent_path();
        if (!parent.empty()) filesystem::create_directories(parent);
        ofstream ofs(path);
        if (!ofs.is_open()) ERROR("Cannot open factory file for writing: " + path);

        int numO = F.OMtime.size();
        ofs << "FACTORY 1\n";
        ofs << "MACHINES " << F.numM << "\n";
        ofs << "OPTYPES " << numO << "\n";
        for (int o = 0; o < numO; o++) {
            vector<pair<int, int> > Alts;
            for (int m = 0; m < (int) F.OMtime[o].size(); m++) {
                if (F.OMtime[o][m] > 0) Alts.emplace_back(m + 1, F.OMtime[o][m]);
            }
            ofs << Alts.size();
            for (auto &[m, t]: Alts) ofs << " " << m << " " << t;
            ofs << "\n";
        }

        if (!F.setupTimes.empty()) {
            if ((int) F.setupTimes.size() != F.numM) ERROR("Setup matrix does not match the number of machines");
            ofs << "SDST\n";
            for (int m = 0; m < F.numM; m++) {
                ofs << "Machine " << m << "\n";
                if ((int) F.setupTimes[m].size() != numO) ERROR("Setup matrix does not match the number of types");
                for (int i = 0; i < numO; i++) {
                    for (int j = 0; j < numO; j++) ofs << (j ? " " : "") << F.setupTimes[m][i][j];
                    ofs << "\n";
                }
            }
        }
        if (!ofs) ERROR("Error writing factory file " + path);
    }

    FactoryFileContents readFactoryFile(const string &path) {
        ifstream ifs(path);
        if (!ifs.is_open()) ERROR("Cannot open factory file " + path);

        FactoryFileContents C;
        if (readKeyword(ifs, "FACTORY", path) != 1) ERROR("Unsupported factory file version in " + path);
        C.numM = readKeyword(ifs, "MACHINES", path);
        int numO = readKeyword(ifs, "OPTYPES", path);
        if (C.numM <= 0 || numO <= 0) ERROR("Malformed factory file " + path + ": no machines or types");

        string line;
        C.Types.resize(numO);
        for (int o = 0; o < numO; o++) {
            if (!nextLine(ifs, line)) ERROR("Unexpected end of factory file " + path + " in OPTYPES");
            istringstream iss(line);
            int na;
            if (!(iss >> na) || na <= 0) ERROR("Malformed OPTYPES line in " + path + ": '" + line + "'");
            for (int a = 0; a < na; a++) {
                int m, t;
                if (!(iss >> m >> t) || m < 1 || m > C.numM || t <= 0)
                    ERROR("Malformed OPTYPES line in " + path + ": '" + line + "'");
                C.Types[o].emplace_back(m - 1, t);
            }
        }

        if (!nextLine(ifs, line)) return C; // no setup times
        if (line.find("SDST") == string::npos) ERROR("Malformed factory file " + path + ": expected SDST, got '" + line + "'");

        C.setupTimes.assign(C.numM, vector<vector<int> >(numO, vector<int>(numO, 0)));
        for (int m = 0; m < C.numM; m++) {
            if (!nextLine(ifs, line) || line.find("Machine") == string::npos)
                ERROR("Malformed factory file " + path + ": expected 'Machine " + to_string(m) + "'");
            for (int i = 0; i < numO; i++) {
                if (!nextLine(ifs, line)) ERROR("Unexpected end of factory file " + path + " in SDST");
                istringstream iss(line);
                for (int j = 0; j < numO; j++) {
                    if (!(iss >> C.setupTimes[m][i][j]))
                        ERROR("Malformed SDST row in " + path + " (machine " + to_string(m) + ", row " + to_string(i) + ")");
                }
            }
        }
        return C;
    }

    void addFactoryTypes(const FactoryFileContents &C, TOperationsTypesMap &Map) {
        for (auto &Alts: C.Types) Map.try_emplace(Alts, Map.size());
    }

    shared_ptr<const FactoryData> buildFactoryData(const FactoryFileContents &C, const TOperationsTypesMap &Map) {
        auto F = make_shared<FactoryData>();
        F->numM = C.numM;
        F->numO = Map.size();

        F->OMtime.assign(F->numO, vector<int>(F->numM, 0));
        for (auto &[Alts, ot]: Map) {
            if (ot < 0 || ot >= F->numO) INTERNAL("Operation type out of range");
            for (auto &[m, t]: Alts) {
                if (m < 0 || m >= F->numM) ERROR("Machine out of range in operation type map");
                F->OMtime[ot][m] = t;
            }
        }

        if (!C.setupTimes.empty()) {
            vector<int> FileToRuntime; // -1: type unknown at runtime
            for (auto &Alts: C.Types) {
                auto it = Map.find(Alts);
                FileToRuntime.push_back(it == Map.end() ? -1 : it->second);
            }
            F->setupTimes.assign(F->numM, vector<vector<int> >(F->numO, vector<int>(F->numO, 0)));
            for (int m = 0; m < F->numM; m++) {
                for (size_t i = 0; i < FileToRuntime.size(); i++) {
                    for (size_t j = 0; j < FileToRuntime.size(); j++) {
                        int ri = FileToRuntime[i], rj = FileToRuntime[j];
                        if (ri < 0 || rj < 0) continue;
                        F->setupTimes[m][ri][rj] = C.setupTimes[m][i][j];
                    }
                }
            }
        }
        return F;
    }
}
