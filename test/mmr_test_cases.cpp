// Clean, focused test cases for MMR implementation
// Each test verifies a specific property that MMR must satisfy

TEST_F(CollectionCurationTest, MMRLambdaBoundaryBehavior) {
    // Property: λ=1 must produce identical results to no MMR (pure relevance)
    // This test catches Bug #2 where wrong score was used

    Collection* coll = nullptr;
    auto schema_json = R"({
        "name": "test_collection",
        "fields": [
            {"name": "text", "type": "string"},
            {"name": "category", "type": "string", "facet": true},
            {"name": "score", "type": "int32"}
        ]
    })"_json;

    // Create documents with clear scoring and similarity patterns
    std::vector<nlohmann::json> documents = {
        R"({"text": "alpha", "category": "A", "score": 100})"_json,  // 0: Highest score
        R"({"text": "beta",  "category": "A", "score": 90})"_json,   // 1: Same category as 0
        R"({"text": "gamma", "category": "B", "score": 85})"_json,   // 2: Different category
        R"({"text": "delta", "category": "A", "score": 80})"_json,   // 3: Same category as 0,1
        R"({"text": "epsilon", "category": "B", "score": 75})"_json, // 4: Same category as 2
    };

    auto collection_create_op = collectionManager.create_collection(schema_json);
    ASSERT_TRUE(collection_create_op.ok());
    coll = collection_create_op.get();

    for (auto const &json: documents) {
        auto add_op = coll->add(json.dump());
        ASSERT_TRUE(add_op.ok());
    }

    // Step 1: Get baseline ranking without MMR
    std::map<std::string, std::string> req_params = {
        {"collection", "test_collection"},
        {"q", "*"},
        {"sort_by", "score:desc"}
    };

    nlohmann::json embedded_params;
    std::string json_res;
    auto search_op = collectionManager.do_search(req_params, embedded_params, json_res, 0);
    ASSERT_TRUE(search_op.ok());

    auto res_obj = nlohmann::json::parse(json_res);
    std::vector<std::string> baseline_order;
    for (size_t i = 0; i < res_obj["hits"].size(); i++) {
        baseline_order.push_back(res_obj["hits"][i]["document"]["id"]);
    }
    // Baseline should be: [0, 1, 2, 3, 4] (pure score order)

    // Step 2: Setup MMR with diversity on category
    auto& ov_manager = CurationIndexManager::get_instance();
    auto curation_json = R"({
        "id": "test_mmr",
        "rule": {"tags": ["mmr_test"]},
        "diversity": {
            "similarity_metric": [{
                "field": "category",
                "method": "equality"
            }]
        }
    })"_json;

    curation_t curation;
    auto op = curation_t::parse(curation_json, "", curation, "", {}, {});
    ASSERT_TRUE(op.ok());
    ov_manager.upsert_curation_item("test_collection", curation_json);
    coll->set_curation_sets({"test_collection"});

    // Step 3: Test λ=1.0 (should match baseline exactly)
    req_params["curation_tags"] = "mmr_test";
    req_params["diversity_lambda"] = "1.0";

    search_op = collectionManager.do_search(req_params, embedded_params, json_res, 0);
    ASSERT_TRUE(search_op.ok());
    res_obj = nlohmann::json::parse(json_res);

    ASSERT_EQ(baseline_order.size(), res_obj["hits"].size());
    for (size_t i = 0; i < baseline_order.size(); i++) {
        ASSERT_EQ(baseline_order[i], res_obj["hits"][i]["document"]["id"])
            << "λ=1.0 must preserve original ranking at position " << i;
    }

    // Step 4: Test λ=0.0 (maximum diversity - should alternate categories)
    req_params["diversity_lambda"] = "0.0";
    search_op = collectionManager.do_search(req_params, embedded_params, json_res, 0);
    ASSERT_TRUE(search_op.ok());
    res_obj = nlohmann::json::parse(json_res);

    // With λ=0, expect maximum diversity: categories should alternate where possible
    // First doc is always highest score (0:A), then should pick different category (2:B), then (1:A), etc.
    std::string prev_category = "";
    int consecutive_same = 0;
    for (size_t i = 0; i < res_obj["hits"].size(); i++) {
        std::string curr_category = res_obj["hits"][i]["document"]["category"];
        if (curr_category == prev_category) {
            consecutive_same++;
        } else {
            consecutive_same = 0;
        }
        // With pure diversity, shouldn't have more than 1 consecutive same category
        // until we run out of diverse options
        if (i < 3) { // In first 3 results where we have options
            ASSERT_LE(consecutive_same, 0)
                << "λ=0 should maximize diversity, but found consecutive same categories";
        }
        prev_category = curr_category;
    }

    collectionManager.drop_collection("test_collection");
}

TEST_F(CollectionCurationTest, MMRGreedyAlgorithmCorrectness) {
    // Property: MMR must compare against ALL previously selected documents
    // This test catches Bug #1 where only last selected was checked

    Collection* coll = nullptr;
    auto schema_json = R"({
        "name": "greedy_test",
        "fields": [
            {"name": "text", "type": "string"},
            {"name": "tag1", "type": "string", "facet": true},
            {"name": "tag2", "type": "string", "facet": true},
            {"name": "score", "type": "int32"}
        ]
    })"_json;

    // Documents designed to fail if only checking last selected:
    // Doc 0 and 2 share tag1, Doc 1 and 2 share tag2
    // If only checking last selected, doc 2 would be selected 3rd
    // If checking all selected, doc 2 should be penalized by BOTH 0 and 1
    std::vector<nlohmann::json> documents = {
        R"({"text": "first",  "tag1": "X", "tag2": "A", "score": 100})"_json,  // 0
        R"({"text": "second", "tag1": "Y", "tag2": "B", "score": 95})"_json,   // 1
        R"({"text": "third",  "tag1": "X", "tag2": "B", "score": 90})"_json,   // 2: Similar to BOTH 0 and 1
        R"({"text": "fourth", "tag1": "Z", "tag2": "C", "score": 85})"_json,   // 3: Different from all
    };

    auto collection_create_op = collectionManager.create_collection(schema_json);
    ASSERT_TRUE(collection_create_op.ok());
    coll = collection_create_op.get();

    for (auto const &json: documents) {
        auto add_op = coll->add(json.dump());
        ASSERT_TRUE(add_op.ok());
    }

    // Setup MMR with similarity on both tag fields
    auto& ov_manager = CurationIndexManager::get_instance();
    auto curation_json = R"({
        "id": "greedy_mmr",
        "rule": {"tags": ["greedy_test"]},
        "diversity": {
            "similarity_metric": [
                {"field": "tag1", "method": "equality", "weight": 1.0},
                {"field": "tag2", "method": "equality", "weight": 1.0}
            ]
        }
    })"_json;

    curation_t curation;
    auto op = curation_t::parse(curation_json, "", curation, "", {}, {});
    ASSERT_TRUE(op.ok());
    ov_manager.upsert_curation_item("greedy_test", curation_json);
    coll->set_curation_sets({"greedy_test"});

    // Run with λ=0.5 for balanced relevance/diversity
    std::map<std::string, std::string> req_params = {
        {"collection", "greedy_test"},
        {"q", "*"},
        {"sort_by", "score:desc"},
        {"curation_tags", "greedy_test"},
        {"diversity_lambda", "0.5"}
    };

    nlohmann::json embedded_params;
    std::string json_res;
    auto search_op = collectionManager.do_search(req_params, embedded_params, json_res, 0);
    ASSERT_TRUE(search_op.ok());

    auto res_obj = nlohmann::json::parse(json_res);

    // Expected order with correct MMR (checking all selected):
    // 1st: Doc 0 (highest score)
    // 2nd: Doc 1 (second highest, different from 0)
    // 3rd: Doc 3 (NOT doc 2, because doc 2 is similar to BOTH 0 and 1)
    // 4th: Doc 2 (lowest MMR due to similarity to both 0 and 1)

    ASSERT_EQ("0", res_obj["hits"][0]["document"]["id"]);
    ASSERT_EQ("1", res_obj["hits"][1]["document"]["id"]);
    ASSERT_EQ("3", res_obj["hits"][2]["document"]["id"])
        << "Doc 3 should be selected before Doc 2 when checking ALL selected documents";
    ASSERT_EQ("2", res_obj["hits"][3]["document"]["id"]);

    collectionManager.drop_collection("greedy_test");
}

TEST_F(CollectionCurationTest, MMRSearchTypeIndependence) {
    // Property: MMR should work correctly with text, vector, and hybrid search
    // Critical: λ=1 should preserve ranking for all search types

    Collection* coll = nullptr;
    auto schema_json = R"({
        "name": "search_types",
        "fields": [
            {"name": "title", "type": "string"},
            {"name": "embedding", "type": "float[]", "embed": {"from": ["title"], "model_config": {"model_name": "ts/e5-small"}}},
            {"name": "category", "type": "string", "facet": true}
        ]
    })"_json;

    std::vector<nlohmann::json> documents = {
        R"({"title": "Machine Learning Basics", "category": "AI"})"_json,
        R"({"title": "Deep Learning Fundamentals", "category": "AI"})"_json,
        R"({"title": "Python Programming", "category": "Programming"})"_json,
        R"({"title": "Data Science Tools", "category": "DataScience"})"_json,
    };

    auto collection_create_op = collectionManager.create_collection(schema_json);
    ASSERT_TRUE(collection_create_op.ok());
    coll = collection_create_op.get();

    for (auto const &json: documents) {
        auto add_op = coll->add(json.dump());
        ASSERT_TRUE(add_op.ok());
    }

    // Setup MMR
    auto& ov_manager = CurationIndexManager::get_instance();
    auto curation_json = R"({
        "id": "search_type_mmr",
        "rule": {"tags": ["search_test"]},
        "diversity": {
            "similarity_metric": [{
                "field": "category",
                "method": "equality"
            }]
        }
    })"_json;

    curation_t curation;
    auto op = curation_t::parse(curation_json, "", curation, "", {}, {});
    ASSERT_TRUE(op.ok());
    ov_manager.upsert_curation_item("search_types", curation_json);
    coll->set_curation_sets({"search_types"});

    // Test 1: Text-only search with λ=1
    std::map<std::string, std::string> text_params = {
        {"collection", "search_types"},
        {"q", "learning"},
        {"query_by", "title"}
    };

    nlohmann::json embedded_params;
    std::string json_res_baseline, json_res_mmr;

    // Baseline without MMR
    auto search_op = collectionManager.do_search(text_params, embedded_params, json_res_baseline, 0);
    ASSERT_TRUE(search_op.ok());

    // With MMR λ=1
    text_params["curation_tags"] = "search_test";
    text_params["diversity_lambda"] = "1.0";
    search_op = collectionManager.do_search(text_params, embedded_params, json_res_mmr, 0);
    ASSERT_TRUE(search_op.ok());

    auto baseline_obj = nlohmann::json::parse(json_res_baseline);
    auto mmr_obj = nlohmann::json::parse(json_res_mmr);

    // Verify same order
    for (size_t i = 0; i < baseline_obj["hits"].size() && i < mmr_obj["hits"].size(); i++) {
        ASSERT_EQ(baseline_obj["hits"][i]["document"]["id"],
                  mmr_obj["hits"][i]["document"]["id"])
            << "Text search: λ=1 must preserve ranking at position " << i;
    }

    // Test 2: Hybrid search with λ=1
    std::map<std::string, std::string> hybrid_params = {
        {"collection", "search_types"},
        {"q", "machine learning"},
        {"query_by", "title,embedding"},
        {"alpha", "0.5"}  // Equal weight to text and vector
    };

    // Baseline without MMR
    search_op = collectionManager.do_search(hybrid_params, embedded_params, json_res_baseline, 0);
    ASSERT_TRUE(search_op.ok());

    // With MMR λ=1
    hybrid_params["curation_tags"] = "search_test";
    hybrid_params["diversity_lambda"] = "1.0";
    search_op = collectionManager.do_search(hybrid_params, embedded_params, json_res_mmr, 0);
    ASSERT_TRUE(search_op.ok());

    baseline_obj = nlohmann::json::parse(json_res_baseline);
    mmr_obj = nlohmann::json::parse(json_res_mmr);

    // Verify same order for hybrid search
    for (size_t i = 0; i < baseline_obj["hits"].size() && i < mmr_obj["hits"].size(); i++) {
        ASSERT_EQ(baseline_obj["hits"][i]["document"]["id"],
                  mmr_obj["hits"][i]["document"]["id"])
            << "Hybrid search: λ=1 must preserve ranking at position " << i;
    }

    collectionManager.drop_collection("search_types");
}

TEST_F(CollectionCurationTest, MMRDiversityWindowEffect) {
    // Property: Diversity window should trade off performance for global diversity
    // Smaller windows should still maintain local diversity

    Collection* coll = nullptr;
    auto schema_json = R"({
        "name": "window_test",
        "fields": [
            {"name": "id", "type": "string"},
            {"name": "group", "type": "string", "facet": true},
            {"name": "score", "type": "int32"}
        ]
    })"_json;

    // Create 20 documents in 4 groups
    std::vector<nlohmann::json> documents;
    int score = 100;
    for (int i = 0; i < 20; i++) {
        char group = 'A' + (i % 4);
        documents.push_back(nlohmann::json::parse(
            fmt::format(R"({{"id": "doc_{}", "group": "{}", "score": {}}})", i, group, score--)
        ));
    }

    auto collection_create_op = collectionManager.create_collection(schema_json);
    ASSERT_TRUE(collection_create_op.ok());
    coll = collection_create_op.get();

    for (auto const &json: documents) {
        auto add_op = coll->add(json.dump());
        ASSERT_TRUE(add_op.ok());
    }

    // Setup MMR
    auto& ov_manager = CurationIndexManager::get_instance();
    auto curation_json = R"({
        "id": "window_mmr",
        "rule": {"tags": ["window_test"]},
        "diversity": {
            "similarity_metric": [{
                "field": "group",
                "method": "equality"
            }]
        }
    })"_json;

    curation_t curation;
    auto op = curation_t::parse(curation_json, "", curation, "", {}, {});
    ASSERT_TRUE(op.ok());
    ov_manager.upsert_curation_item("window_test", curation_json);
    coll->set_curation_sets({"window_test"});

    // Test with different window sizes
    std::vector<int> window_sizes = {250, 10, 3};  // Full, medium, small
    std::map<int, int> window_to_consecutive_same;

    for (int window_size : window_sizes) {
        std::map<std::string, std::string> req_params = {
            {"collection", "window_test"},
            {"q", "*"},
            {"sort_by", "score:desc"},
            {"curation_tags", "window_test"},
            {"diversity_lambda", "0.3"},  // Strong diversity
            {"diversity_limit", "20"},
            {"diversity_window", std::to_string(window_size)}
        };

        nlohmann::json embedded_params;
        std::string json_res;
        auto search_op = collectionManager.do_search(req_params, embedded_params, json_res, 0);
        ASSERT_TRUE(search_op.ok());

        auto res_obj = nlohmann::json::parse(json_res);

        // Measure maximum consecutive documents from same group
        std::string prev_group = "";
        int consecutive = 0;
        int max_consecutive = 0;

        for (size_t i = 0; i < res_obj["hits"].size(); i++) {
            std::string curr_group = res_obj["hits"][i]["document"]["group"];
            if (curr_group == prev_group) {
                consecutive++;
                max_consecutive = std::max(max_consecutive, consecutive);
            } else {
                consecutive = 1;
            }
            prev_group = curr_group;
        }

        window_to_consecutive_same[window_size] = max_consecutive;
    }

    // Larger windows should have better global diversity (fewer consecutive same groups)
    ASSERT_LE(window_to_consecutive_same[250], window_to_consecutive_same[10])
        << "Full window should have better or equal diversity than window=10";

    ASSERT_LE(window_to_consecutive_same[10], window_to_consecutive_same[3])
        << "Window=10 should have better or equal diversity than window=3";

    // Even small window should provide some diversity
    ASSERT_LE(window_to_consecutive_same[3], 5)
        << "Even window=3 should prevent long runs of same group";

    collectionManager.drop_collection("window_test");
}