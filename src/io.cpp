//
// Created by tsliwins on 24.11.2025.
//
#include "io.h"
#include <concepts>
#include <filesystem>
#include <vector>
#include <string>
#include <iostream>
#include <stdexcept>
#include <limits.h>
#include "chof.h"
#include "Generator.h"
#include "JobshopConstructionHeuristic.h"
#include "options.h"

#include <boost/archive/binary_oarchive.hpp>
#include <boost/archive/binary_iarchive.hpp>
#include <boost/serialization/map.hpp>
#include <boost/serialization/vector.hpp>
#include <boost/serialization/utility.hpp>

#include "utils.h"
#include "FFN.h"

#include "JobshopData.h"
#include "DataExport.h"
#include "ScheduleValidator.h"
#include "JobshopDrawer.h"

namespace jobshop {
    namespace fs = std::filesystem;

    /**
     * @brief Parses a single Flexible Job Shop (.fjs) file and populates a JobshopData structure.
     * * Reads machine counts, job sequences, operation alternatives, and optionally SDST matrices.
     * @param file_name Path to the .fjs file.
     * @param OperationTypesMap Global mapping of alternative configurations to unique Operation IDs.
     * @param M Expected number of machines (used for validation).
     * @param _IOD Output JobshopData structure to populate.
     */
    void readFjsFile(string file_name, const map<vector<pair<int, int> >, int> &OperationTypesMap, int M,
                     JobshopData &_IOD) {
        JobshopData IOD;

        auto getOT = [&](vector<pair<int, int> > &data) -> int {
            auto it = OperationTypesMap.find(data);
            if (it == OperationTypesMap.end()) {
                ERROR("Unknown operation type.");
            }
            return it->second;
        };

        auto ifs = nnutils::openFileWithDirs<ifstream>(file_name);

        IOD.name = std::filesystem::path(file_name).filename().string();
        IOD.Jobs.clear();

        int jidx = 0;
        int line_number = 0;
        std::string line;
        bool reading_setups = false;
        while (std::getline(ifs, line)) {
            // Skip empty lines
            if (line.empty() || line.find_first_not_of(" \t\r\n") == std::string::npos) continue;
            if (line.find("SDST") != std::string::npos) {
                reading_setups = true;
                break; // Exit main loop, read setup times in separate loop
            }

            // Read each line
            std::vector<int> numbers;
            std::istringstream iss(line);
            int num;

            while (iss >> num) {
                // Extract numbers from the line
                numbers.push_back(num);
            }

            if (numbers.empty()) continue;

            if (line_number == 0) {
                IOD.numJ = numbers[0];
                IOD.numM = numbers[1];
                if (IOD.numM != M) {
                    ERROR("Inconsistent number of machines in the input file (" + file_name + ": " + to_string(IOD.numM)
                        + " != " + to_string(M) + ")");
                }
            } else {
                set<int> OTs;
                IOD.Jobs.push_back(JobshopData::JType());
                IOD.Jobs.back().idx = jidx;
                jidx++;

                int idx = 1;

                // Analyze all the operations
                for (int i = 0; i < numbers[0]; i++) {
                    vector<pair<int, int> > Alternatives;
                    int num_alt = numbers[idx++];
                    for (int a = 0; a < num_alt; a++) {
                        int m = numbers[idx++] - 1;
                        int t = numbers[idx++];
                        if (m >= IOD.numM) INTERNAL("m > numM");

                        Alternatives.push_back(make_pair(m, t));
                    }

                    int ot = getOT(Alternatives);
                    if (OTs.find(ot) != OTs.end()) {
                        ERROR("There may be only one operation of a give type in a single job (" + file_name + ": " +
                            to_string(line_number) + ", op:" + to_string(i) +")");
                    }
                    IOD.Jobs.back().Ops.push_back(ot);
                }
            }
            line_number++;
        }

        IOD.numO = OperationTypesMap.size();
        IOD.numJ = IOD.Jobs.size();

        auto Factory = make_shared<FactoryData>();
        Factory->numM = IOD.numM;
        Factory->numO = IOD.numO;

        Factory->OMtime.assign(IOD.numO, vector<int>(IOD.numM, 0));

        for (auto &OT: OperationTypesMap) {
            auto &Alts = OT.first;
            int ot = OT.second;
            if (ot >= IOD.numO) INTERNAL("Operation out of range");
            for (auto &alt: Alts) {
                if (alt.first >= IOD.numM) INTERNAL("Machine out of range");
                Factory->OMtime[ot][alt.first] = alt.second;
            }
        }
        // setupTimes is indexed [Machine][FromOp][ToOp] (see JobshopData.h), so
        // the outer dimension must be numM and the two inner dimensions numO.
        Factory->setupTimes.assign(IOD.numM, std::vector<std::vector<int> >(IOD.numO, std::vector<int>(IOD.numO, 0)));

        if (reading_setups) {
            // The matrices in the file are indexed by the generator's operation type ids, which differ from the
            // runtime ids (OperationTypesMap). The OPTYPES section lists the alternatives of each file type id,
            // which lets us translate file ids to runtime ids.
            vector<vector<vector<int> > > FileSetup(IOD.numM);
            for (int m = 0; m < IOD.numM; ++m) {
                // Skipping "Machine X" line
                std::getline(ifs, line);
                while (true) {
                    // Rows of a machine matrix; their number equals the number of file types (read until OPTYPES / next machine)
                    auto pos = ifs.tellg();
                    if (!std::getline(ifs, line)) break;
                    if (line.find("Machine") != std::string::npos || line.find("OPTYPES") != std::string::npos) {
                        ifs.seekg(pos);
                        break;
                    }
                    std::istringstream iss(line);
                    vector<int> row;
                    for (int val; iss >> val;) row.push_back(val);
                    if (!row.empty()) FileSetup[m].push_back(row);
                }
            }

            vector<int> FileToRuntime; // file type id -> runtime type id (-1: type unknown at runtime)
            bool has_optypes = false;
            while (std::getline(ifs, line)) {
                if (line.find("OPTYPES") != std::string::npos) {
                    has_optypes = true;
                    continue;
                }
                if (!has_optypes) continue;
                std::istringstream iss(line);
                int na;
                if (!(iss >> na)) continue;
                vector<pair<int, int> > Alternatives;
                for (int a = 0; a < na; a++) {
                    int mm, t;
                    iss >> mm >> t;
                    Alternatives.push_back(make_pair(mm - 1, t));
                }
                auto it = OperationTypesMap.find(Alternatives);
                FileToRuntime.push_back(it == OperationTypesMap.end() ? -1 : it->second);
            }
            if (!has_optypes) {
                ERROR("File " + file_name + " has SDST but no OPTYPES section (generated by an older version), "
                    "regenerate the data.");
            }
            for (int m = 0; m < IOD.numM; ++m) {
                if (FileSetup[m].size() != FileToRuntime.size()) {
                    ERROR("SDST matrix size differs from the OPTYPES section in " + file_name);
                }
                for (size_t i = 0; i < FileToRuntime.size(); ++i) {
                    for (size_t j = 0; j < FileToRuntime.size(); ++j) {
                        int ri = FileToRuntime[i], rj = FileToRuntime[j];
                        if (ri < 0 || rj < 0 || j >= FileSetup[m][i].size()) continue;
                        Factory->setupTimes[m][ri][rj] = FileSetup[m][i][j];
                    }
                }
            }
        }

        IOD.factory = Factory;
        _IOD = IOD;
    }

    /**
     * @brief Reads all .fjs files from a directory into a vector of JobshopData.
     * @param dir_path Path to the directory containing datasets.
     * @param OperationTypesMap Global mapping of operations.
     * @param M Expected number of machines.
     * @param IODs Output vector populated with parsed problem instances.
     */
    void readFjsDir(string dir_path, const map<vector<pair<int, int> >, int> &OperationTypesMap, int M,
                    vector<JobshopData> &IODs) {
        IODs.clear();

        // Check if directory exists
        if (!fs::exists(dir_path) || !fs::is_directory(dir_path)) {
            ERROR("Directory does not exist or is not a directory: " + dir_path);
        }

        // Iterate through directory entries
        for (const auto &entry: fs::directory_iterator(dir_path)) {
            if (entry.is_regular_file() && entry.path().extension() == ".fjs") {
                JobshopData IOD;
                readFjsFile(entry.path().string(), OperationTypesMap, M, IOD);

                IODs.push_back(IOD);
            }
        }
    }


    /**
     * @brief Extracts operation types and machine count from a single file without fully parsing jobs.
     * * Used in a preliminary pass to build a global vocabulary of operations before loading the dataset.
     * @param file_name Path to the .fjs file.
     * @param OperationTypesMap Map to be updated with new unique operation combinations.
     * @param M Reference to the global machine count (updated and validated).
     */
    void extractOperationTypesMachinesFromFile(string file_name, map<vector<pair<int, int> >, int> &OperationTypesMap,
                                               int &M) {
        auto get_or_insert = [&](vector<pair<int, int> > &data) -> int {
            auto [it, inserted] = OperationTypesMap.try_emplace(data, OperationTypesMap.size());
            return it->second;
        };

        auto ifs = nnutils::openFileWithDirs<ifstream>(file_name);


        string name = std::filesystem::path(file_name).filename().string();

        int jidx = 0;
        int line_number = 0;
        std::string line;

        while (std::getline(ifs, line)) {
            // Read each line
            std::vector<int> numbers;
            std::istringstream iss(line);
            int num;

            if (line.find("SDST") != std::string::npos) {
                break; // Exit main loop, read setup times in separate loop // TODO: SETUP TIMES
            }

            while (iss >> num) {
                // Extract numbers from the line
                numbers.push_back(num);
            }

            if (numbers.empty()) continue;

            if (line_number == 0) {
                if (M > 0 && M != numbers[1]) {
                    INTERNAL(
                        "Inconsistent number of machines over input files (" + file_name + ": " + to_string(numbers[1])
                        + " != " + to_string(M) + ")");
                }
                M = numbers[1];
            } else {
                int idx = 1;

                // Analyze all the operations
                for (int i = 0; i < numbers[0]; i++) {
                    vector<pair<int, int> > Alternatives;
                    int num_alt = numbers[idx++];
                    for (int a = 0; a < num_alt; a++) {
                        int m = numbers[idx++] - 1;
                        int t = numbers[idx++];
                        if (m >= M) INTERNAL("m > M");

                        Alternatives.push_back(make_pair(m, t));
                    }

                    get_or_insert(Alternatives);
                }
            }

            line_number++;
        }
    }

    /**
     * @brief Scans a directory of .fjs files to build a global map of operation types across the entire dataset.
     * @param dir_name Path to the input directory.
     * @param OperationTypesMap Output map to store global operations.
     * @param M Output variable to store the verified machine count across all files.
     */
    void extractOperationTypesAndMFromDir(string dir_name, map<vector<pair<int, int> >, int> &OperationTypesMap,
                                          int &M) {
        // Check if directory exists
        if (!fs::exists(dir_name) || !fs::is_directory(dir_name)) {
            ERROR("Directory does not exist or is not a directory: " + dir_name);
        }

        // init
        OperationTypesMap.clear();
        M = 0;

        // Iterate through directory entries
        for (const auto &entry: fs::directory_iterator(dir_name)) {
            if (entry.is_regular_file() && entry.path().extension() == ".fjs") {
                extractOperationTypesMachinesFromFile(entry.path().string(), OperationTypesMap, M);
            }
        }
    }

    /**
     * @brief Entry point for generating instances based on Brandimarte benchmarks.
     * * Generates variations of a standard Brandimarte layout and exports them to .fjs format.
     * @param Cfg Parsed command line arguments.
     */
    void generateBrandimarte(Config Cfg) {
        typedef jobshop::GeneratorTxt GeneratorType;
        typedef GeneratorType::GenConfigType GenConfigType;
        typedef nnutils::FFN ASType;
        typedef jobshop::JobshopConstructionHeuristic<ASType, GenConfigType> TCHType;

        vector<TCHType::DataType> TotalData;

        string mkname = "BrandimarteMk" + to_string(Cfg.brandimarte);


        GenConfigType GConfTmp;
        GConfTmp.txtFileName = "Brandimarte/" + mkname + ".fjs";
        GConfTmp.seed = Cfg.seed;
        GConfTmp.seedCommon = Cfg.common_seed;
        GConfTmp.multiTask = false;
        GConfTmp.RangeJ = make_pair(.8f, 1.2f);
        GConfTmp.setupConfig.variant = jobshop::parseSetupVariant(Cfg.setup_variant);
        GConfTmp.setupConfig.eta = Cfg.setup_eta;
        GConfTmp.setupConfig.a = Cfg.setup_a;
        GConfTmp.setupConfig.b = Cfg.setup_b;
        GConfTmp.setupConfig.alpha = Cfg.setup_alpha;

        GeneratorType Generator(GConfTmp);

        Generator.load(Cfg.seed, Cfg.set_size, TotalData);

        jobshop::dataExport_fjs(TotalData, Cfg.output_dir + "/", mkname);

        auto ofs = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/" + "parameters.txt");
        ofs << Cfg;
    }

    /**
     * @brief Entry point for generating purely random synthetic Job Shop instances.
     * @param Cfg Parsed command line arguments defining parameters like machines, operations, and durations.
     */
    void generateRandom(Config Cfg) {
        typedef jobshop::GeneratorRnd GeneratorType;
        typedef GeneratorType::GenConfigType GenConfigType;
        typedef nnutils::FFN ASType;
        typedef jobshop::JobshopConstructionHeuristic<ASType, GenConfigType> TCHType;

        GenConfigType GConfTmp;
        GConfTmp.nameBase = "synthetic"; // the name of the last dir
        GConfTmp.seedCommon = Cfg.common_seed;
        GConfTmp.seed = Cfg.seed;
        GConfTmp.numM = Cfg.machines;
        GConfTmp.numO = Cfg.operation_types;
        GConfTmp.multiOperation = false;
        GConfTmp.RangeOM = {Cfg.num_alt_min, Cfg.num_alt_max};
        GConfTmp.RangeJ = {Cfg.jobs_min, Cfg.jobs_max};
        GConfTmp.RangeJO = {Cfg.job_len_min, Cfg.job_len_max};
        GConfTmp.RangeD = {Cfg.t_min, Cfg.t_max};
        GConfTmp.setupConfig.variant = jobshop::parseSetupVariant(Cfg.setup_variant);
        GConfTmp.setupConfig.eta = Cfg.setup_eta;
        GConfTmp.setupConfig.a = Cfg.setup_a;
        GConfTmp.setupConfig.b = Cfg.setup_b;
        GConfTmp.setupConfig.alpha = Cfg.setup_alpha;

        GeneratorType Generator(GConfTmp);

        vector<TCHType::DataType> TotalData;

        Generator.load(Cfg.seed, Cfg.set_size, TotalData);
        jobshop::dataExport_fjs(TotalData, Cfg.output_dir + "/", GConfTmp.nameBase);

        auto ofs = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/" + "parameters.txt");
        ofs << Cfg;
    }

    /**
     * @brief Main pipeline for training the Neural Network Constructive Heuristic using CMA-ES.
     * * 1. Reads the dataset and extracts operation types.
     * * 2. Splits data into Training and Validation (TSS) sets.
     * * 3. Configures the CMA-ES optimizer and FFN topology.
     * * 4. Runs the learning loop and serializes the resulting model.
     * @param Cfg Parsed command line arguments.
     */
    void train(Config Cfg) {
        std::filesystem::current_path(".");

        typedef jobshop::GeneratorRnd GeneratorType;

        typedef GeneratorType::GenConfigType GenConfigType;

        typedef nnutils::FFN ASType;
        typedef jobshop::JobshopConstructionHeuristic<ASType, GenConfigType> TCHType;

        static_assert(chof::ConstructionHeuristicConcept<TCHType>);
        static_assert(requires(TCHType &h, const TCHType &ch) {
            { h.getConfig() } -> std::same_as<TCHType::ConfigType &>;
            { ch.getConfig() } -> std::same_as<const TCHType::ConfigType &>;
        });

        TOperationsTypesMap OperationTypesMap;
        int M;
        vector<JobshopData> TotalData;

        cout << "Reading operation types from the input data..." << endl;
        extractOperationTypesAndMFromDir(Cfg.files_dir, OperationTypesMap, M);

        cout << "Reading input data..." << endl;
        readFjsDir(Cfg.files_dir, OperationTypesMap, M, TotalData);

        cout << to_string(TotalData.size()) << " files read." << endl;

        if (Cfg.val_set_size * 2 > TotalData.size()) {
            ERROR("Too small traing data set (Cfg.val_set_size < 2 * TotalData.size())");
        }

        vector<JobshopData> ValidationData(TotalData.begin(), TotalData.begin() + Cfg.val_set_size);
        TotalData.erase(TotalData.begin(), TotalData.begin() + Cfg.val_set_size);

        GenConfigType GConf;
        GConf.nameBase = "fjsp"; //Cfg.run_name;
        GConf.seedCommon = 1;
        GConf.seed = 10000;
        GConf.numM = M;
        GConf.numO = OperationTypesMap.size();
        GConf.multiOperation = false;
        GConf.RangeOM = make_pair<int, int>(0, 0);
        GConf.RangeJ = make_pair<int, int>(0, 0);
        GConf.RangeJO = make_pair<int, int>(0, 0);
        GConf.RangeD = make_pair<int, int>(0, 0);


        chof::LearnConfig LConf;
        LConf.trainingDataSize = Cfg.batch_size;
        LConf.seed = 1;
        LConf.population = Cfg.population;
        LConf.NumEvals = {Cfg.max_evals};
        LConf.Sigmas = {Cfg.sigma};
        LConf.mt_feval = true;
        LConf.quiet = false;
        LConf.itersToValidate = 10;
        LConf.numValidationThreads = 24;
        LConf.storeProgressInfo = true;
        LConf.progressFile = Cfg.output_dir + "/progress.csv";
        LConf.checkpointFile = Cfg.output_dir + "/checkpoint.dat";
        LConf.resume = Cfg.resume;
        LConf.checkpointEvery = std::max(1, Cfg.checkpoint_every);

        typename TCHType::ConfigType CHConf = {
            .desc = "Flexible Job Shop Constructive Heuristic",
            .noAutoScaleEval = false,
            .autoScale = false,
            .autoScaleNumOperationsInfo = false,
            .nextOperationInfo = false,
            .numOperationsInfo = true,
            .numAllOperationsInfo = false,
            .setupTimeInfo = true,
            .numM = GConf.numM,
            .numO = GConf.numO,
            .AConf = {
                .
                numInputs = 2 * GConf.numM + 2 * GConf.numO + GConf.numO + 1 + 1, // +1: setup time
                .Topology = {Cfg.layer1, Cfg.layer2, 1}
            },
            .GConf = GConf,
            .setupMode = parseSetupMode(Cfg.setup_mode)
        };

        {
            auto ifs = ifstream(Cfg.output_dir + "/network.dat", ios::binary);
            if (ifs.is_open()) {
                ERROR("Results file already present, remove it, exiting... (" +Cfg.output_dir + "/network.dat)");
            }
        }
        if (!Cfg.resume && std::filesystem::exists(Cfg.output_dir + "/checkpoint.dat")) {
            ERROR("Checkpoint present in " + Cfg.output_dir + ", use --resume to continue or remove it");
        }


        LearnConfig LConfig = LConf;

#ifndef NDEBUG
        LConfig.mt_feval = false;
#else
        LConfig.mt_feval = LConf.mt_feval;
#endif

        vector<double> ParamsOut;

        TCHType CH(CHConf);
        TCHType CHOut;

        chof::installStopHandlers();

        double ret = chof::learn(LConfig, CH, TotalData, ValidationData, CHOut);

        if (chof::stopRequested().load()) {
            cout << "Training interrupted; checkpoint saved in " << Cfg.output_dir
                 << "/checkpoint.dat. Re-run with --resume to continue." << endl;
            return;
        }

        {
            auto ofs = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/network.dat", ios::binary);
            boost::archive::binary_oarchive oa(ofs);
            oa << CHOut;
            oa << M;
            oa << OperationTypesMap;

            auto outfile2 = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/operations.txt");
            outfile2 << "operation_type: num_alternatives (machine, time) ..." << endl;
            vector<vector<pair<int, int> > > Ops(OperationTypesMap.size());
            for (auto it: OperationTypesMap) {
                Ops[it.second] = it.first;
            }
            for (int i = 0; i < Ops.size(); i++) {
                auto &Op = Ops[i];
                outfile2 << std::right << std::setw(5) << i << ": ";
                outfile2 << Op.size() << " ";
                for (auto p: Op) {
                    outfile2 << "(" << p.first << ", " << p.second << ") ";
                }
                outfile2 << endl;
            }
        }

        std::error_code rmEc;
        std::filesystem::remove(Cfg.output_dir + "/checkpoint.dat", rmEc);
    }


    /**
     * @brief Main pipeline for testing and evaluating a pre-trained model.
     * * 1. Deserializes the trained Network (network.dat) and its vocabulary.
     * * 2. Runs either inference (single pass) or local optimization on a new dataset.
     * * 3. Logs performance metrics and optionally exports schedules and Gantt charts.
     * @param Cfg Parsed command line arguments.
     */
    void test(Config Cfg) {
        bool single = (Cfg.max_evals == 1);

        std::filesystem::current_path(".");

        typedef jobshop::GeneratorRnd GeneratorType;
        typedef GeneratorType::GenConfigType GenConfigType;
        typedef nnutils::FFN ASType;
        typedef jobshop::JobshopConstructionHeuristic<ASType, GenConfigType> TCHType;

        TOperationsTypesMap OperationTypesMap;
        int M;
        vector<JobshopData> TotalData;

        TCHType BCH;

        {
            cout << "Reading network from " + Cfg.training_output_dir + "/network.dat";
            auto ifs = nnutils::openFileWithDirs<ifstream>(Cfg.training_output_dir + "/network.dat", ios::binary);
            boost::archive::binary_iarchive ia(ifs);
            ia >> BCH;
            ia >> M;
            ia >> OperationTypesMap;
            cout << " ok." << endl << flush;
        }
        BCH.Conf.setupMode = parseSetupMode(Cfg.setup_mode);

        cout << "Reading input data...";
        readFjsDir(Cfg.files_dir, OperationTypesMap, M, TotalData);
        cout << " ok." << endl << flush;

        if (TotalData.empty()) {
            ERROR("No files in directory " + Cfg.files_dir);
        }

        auto ofs_sum = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/summary.csv", ios::app);

        auto ofs_det = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/details.csv", ios::app);


        double sum = 0;
        int num = 0;
        int numInvalid = 0;

        chof::OptConfig OConf;
        OConf.seed = Cfg.seed;
        OConf.population = Cfg.population;
        OConf.NumEvals = {Cfg.max_evals};
        OConf.Sigmas = {Cfg.sigma};
        OConf.mt_feval = true;
        OConf.quiet = true;
        OConf.storeProgressInfo = false;
        OConf.progressFile = "";
        OConf.timeLimit = Cfg.time_limit;


        auto time_start = std::chrono::steady_clock::now();

        for (auto &D: TotalData) {
            typename TCHType::DataType::SolutionType S;

            double time_ms = 0.0;
            auto time_start = std::chrono::steady_clock::now();
            if (single) {
                S = BCH.run(D);
            } else {
                TCHType BCHOut;
                S = chof::opt(OConf, BCH, D, BCHOut);
            }
            auto time_end = std::chrono::steady_clock::now();
            auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(time_end - time_start).count();
            time_ms = (double) elapsed_us / 1000.0;
            D.setSolution(S);

            string violation = jobshop::validateSchedule(D, BCH.Conf.setupMode);
            if (!violation.empty()) {
                WARN("Invalid schedule for " + D.name + ": " + violation);
                numInvalid++;
            }

            cout << "." << flush;

            ofs_det << "eval" << "; " << Cfg.files_dir << "; " << D.name << "; " << S.getObj() << "; " << time_ms << ";"
                    << endl << flush;

            sum += S.getObj();
            num++;
        }

        auto time_end = std::chrono::steady_clock::now();
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_start).count();

        double time_avg_ms = (double) elapsed_ms / TotalData.size();

        ofs_sum << "eval" << "; " << Cfg.files_dir << "; ; " << sum / num << "; " << time_avg_ms << endl << flush;

        cout << endl << (num - numInvalid) << "/" << num << " schedules valid" << endl << flush;
        if (numInvalid > 0) WARN(to_string(numInvalid) + " invalid schedule(s) found");

        if (Cfg.graphics) {
            JobshopDrawer JD;
            for (auto &D: TotalData) {
                JD.drawToFile(D, Cfg.output_dir, ".png");
            }
        }

        if (Cfg.schedules) {
            for (auto &D: TotalData) {
                auto ofs_sch = nnutils::openFileWithDirs<ofstream>(Cfg.output_dir + "/schedule_" + D.name + ".csv");
                D.printSolution(ofs_sch);
            }
        }
    }
}
