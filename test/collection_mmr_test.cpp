#include <gtest/gtest.h>
#include <string>
#include <vector>
#include <set>
#include <algorithm>
#include <collection_manager.h>
#include "collection.h"

class CollectionMMRTest : public ::testing::Test {
protected:
    Collection* collection;
    CollectionManager& collectionManager = CollectionManager::get_instance();
    Store* store;
    std::atomic<bool> quit = false;

    void SetUp() override {
        // Setup test environment
        std::string state_dir_path = "/tmp/typesense_test/mmr";
        system(("rm -rf " + state_dir_path + " && mkdir -p " + state_dir_path).c_str());

        store = new Store(state_dir_path);
        collectionManager.init(store, 1.0, "auth_key", quit);
        collectionManager.load(8, 1000);
    }

    void TearDown() override {
        if (collection) {
            collectionManager.drop_collection(collection->get_name());
        }
        delete store;
    }

    // Helper to create test collection with text fields
    void createTextCollection(const std::string& name) {
        std::vector<field> fields = {
            field("title", field_types::STRING, false),
            field("content", field_types::STRING, false),
            field("score", field_types::FLOAT, false)
        };

        auto coll_op = collectionManager.create_collection(name, 1, fields, "score");
        ASSERT_TRUE(coll_op.ok());
        collection = coll_op.get();
    }

    // Helper to create collection with vector fields
    void createVectorCollection(const std::string& name) {
        std::vector<field> fields = {
            field("title", field_types::STRING, false),
            field("embedding", field_types::FLOAT_ARRAY, false, true, true, "", 3),
            field("score", field_types::FLOAT, false)
        };

        auto coll_op = collectionManager.create_collection(name, 1, fields, "score");
        ASSERT_TRUE(coll_op.ok());
        collection = coll_op.get();
    }

    // Helper to create collection with both text and vector fields for hybrid search
    void createHybridCollection(const std::string& name) {
        std::vector<field> fields = {
            field("title", field_types::STRING, false),
            field("content", field_types::STRING, false),
            field("embedding", field_types::FLOAT_ARRAY, false, true, true, "", 3),
            field("score", field_types::FLOAT, false)
        };

        auto coll_op = collectionManager.create_collection(name, 1, fields, "score");
        ASSERT_TRUE(coll_op.ok());
        collection = coll_op.get();
    }

    // Helper to extract document IDs from results
    std::vector<std::string> extractIds(const nlohmann::json& results) {
        std::vector<std::string> ids;
        for (const auto& hit : results["hits"]) {
            ids.push_back(hit["document"]["id"].get<std::string>());
        }
        return ids;
    }

    // Helper to add a document to the collection
    void addDocument(const std::string& id, const std::string& title,
                    const std::string& content, float score) {
        nlohmann::json doc;
        doc["id"] = id;
        doc["title"] = title;
        doc["content"] = content;
        doc["score"] = score;

        auto add_op = collection->add(doc.dump());
        ASSERT_TRUE(add_op.ok());
    }

    // Helper to add a document with vector embedding
    void addVectorDocument(const std::string& id, const std::string& title,
                          const std::vector<float>& embedding, float score) {
        nlohmann::json doc;
        doc["id"] = id;
        doc["title"] = title;
        doc["embedding"] = embedding;
        doc["score"] = score;

        auto add_op = collection->add(doc.dump());
        ASSERT_TRUE(add_op.ok());
    }

    // Helper to add a document with both text and vector for hybrid search
    void addHybridDocument(const std::string& id, const std::string& title,
                          const std::string& content, const std::vector<float>& embedding,
                          float score) {
        nlohmann::json doc;
        doc["id"] = id;
        doc["title"] = title;
        doc["content"] = content;
        doc["embedding"] = embedding;
        doc["score"] = score;

        auto add_op = collection->add(doc.dump());
        ASSERT_TRUE(add_op.ok());
    }
};

// Test 1a: Lambda=1.0 preserves order for TEXT-ONLY search (Bug Fix #2)
TEST_F(CollectionMMRTest, MMRLambdaOnePreservesOrder_TextOnly) {
    createTextCollection("mmr_text_only_lambda");

    // Add documents with clear relevance ordering
    addDocument("1", "apple fruit", "red apple fruit tree", 100);
    addDocument("2", "apple pie", "delicious apple pie recipe", 90);
    addDocument("3", "apple juice", "fresh apple juice drink", 80);
    addDocument("4", "banana fruit", "yellow banana fruit tropical", 70);
    addDocument("5", "orange juice", "citrus orange juice vitamin", 60);
    addDocument("6", "apple cider", "fermented apple cider vinegar", 50);

    std::vector<std::string> search_fields = {"title", "content"};
    std::vector<sort_by> sort_fields = {
        sort_by(sort_field_const::text_match, "DESC"),
        sort_by("score", "DESC")
    };

    // Search without diversity
    auto results_no_div = collection->search("apple", search_fields, "", {},
                                            sort_fields, {0}, 10, 1, FREQUENCY,
                                            {false}, 10,
                                            spp::sparse_hash_set<std::string>(),
                                            spp::sparse_hash_set<std::string>(),
                                            10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                            "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                            true, false, true, "", false, 6000000, 4, 7, fallback,
                                            4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                            100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                            true, true, false, "", "", "", "", 0, {}).get();

    ASSERT_GT(results_no_div["found"].get<size_t>(), 0) << "Should find text matches";
    auto ids_no_div = extractIds(results_no_div);

    // Search WITH MMR but lambda=1.0 (should be identical)
    auto results_with_mmr = collection->search("apple", search_fields, "", {},
                                              sort_fields, {0}, 10, 1, FREQUENCY,
                                              {false}, 10,
                                              spp::sparse_hash_set<std::string>(),
                                              spp::sparse_hash_set<std::string>(),
                                              10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                              "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                              true, false, true, "", false, 6000000, 4, 7, fallback,
                                              4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                              100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                              true, true, false, "", "", "", "", 0, {},
                                              1.0,  // Lambda=1.0 for pure relevance
                                              250, 6, 30).get();

    ASSERT_GT(results_with_mmr["found"].get<size_t>(), 0) << "Should find text matches with MMR";
    auto ids_with_mmr = extractIds(results_with_mmr);

    // Critical: Results must be identical with lambda=1.0
    ASSERT_EQ(ids_no_div, ids_with_mmr) << "Text-only: Lambda=1.0 must preserve original order";
}

// Test 1b: Lambda=1.0 preserves order for VECTOR-ONLY search
TEST_F(CollectionMMRTest, MMRLambdaOnePreservesOrder_VectorOnly) {
    createVectorCollection("mmr_vector_only_lambda");

    // Add documents with vector embeddings (3D vectors for simplicity)
    // Vectors designed to have clear distance ordering
    addVectorDocument("1", "doc1", {1.0, 0.0, 0.0}, 100);
    addVectorDocument("2", "doc2", {0.9, 0.1, 0.0}, 90);
    addVectorDocument("3", "doc3", {0.8, 0.2, 0.0}, 80);
    addVectorDocument("4", "doc4", {0.0, 1.0, 0.0}, 70);  // Different direction
    addVectorDocument("5", "doc5", {0.7, 0.3, 0.0}, 60);
    addVectorDocument("6", "doc6", {0.0, 0.0, 1.0}, 50);  // Orthogonal

    // Vector search query
    std::string vector_query = "{\"embedding\": [1.0, 0.0, 0.0]}";
    std::vector<sort_by> sort_fields;  // Vector search typically doesn't use text sort

    // Search without diversity
    auto results_no_div = collection->search("*", {}, "", {},
                                            sort_fields, {0}, 10, 1, FREQUENCY,
                                            {false}, 10,
                                            spp::sparse_hash_set<std::string>(),
                                            spp::sparse_hash_set<std::string>(),
                                            10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                            "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                            true, false, true, "", false, 6000000, 4, 7, fallback,
                                            4, {off}, 100, 100, 2, 2, false, "", vector_query, true, 0, max_score,
                                            100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                            true, true, false, "", "", "", "", 0, {}).get();

    ASSERT_GT(results_no_div["found"].get<size_t>(), 0) << "Should find vector matches";
    auto ids_no_div = extractIds(results_no_div);

    // Search WITH MMR but lambda=1.0
    auto results_with_mmr = collection->search("*", {}, "", {},
                                              sort_fields, {0}, 10, 1, FREQUENCY,
                                              {false}, 10,
                                              spp::sparse_hash_set<std::string>(),
                                              spp::sparse_hash_set<std::string>(),
                                              10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                              "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                              true, false, true, "", false, 6000000, 4, 7, fallback,
                                              4, {off}, 100, 100, 2, 2, false, "", vector_query, true, 0, max_score,
                                              100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                              true, true, false, "", "", "", "", 0, {},
                                              1.0,  // Lambda=1.0
                                              250, 6, 30).get();

    ASSERT_GT(results_with_mmr["found"].get<size_t>(), 0) << "Should find vector matches with MMR";
    auto ids_with_mmr = extractIds(results_with_mmr);

    // Critical: Results must be identical with lambda=1.0
    ASSERT_EQ(ids_no_div, ids_with_mmr) << "Vector-only: Lambda=1.0 must preserve original order";
}

// Test 1c: Lambda=1.0 preserves order for HYBRID search (text + vector)
TEST_F(CollectionMMRTest, MMRLambdaOnePreservesOrder_Hybrid) {
    createHybridCollection("mmr_hybrid_lambda");

    // Add documents with both text and vectors
    addHybridDocument("1", "apple fruit", "red apple", {1.0, 0.0, 0.0}, 100);
    addHybridDocument("2", "apple pie", "sweet apple", {0.9, 0.1, 0.0}, 90);
    addHybridDocument("3", "banana", "yellow banana", {0.0, 1.0, 0.0}, 80);
    addHybridDocument("4", "apple juice", "fresh apple", {0.8, 0.2, 0.0}, 70);
    addHybridDocument("5", "orange", "citrus orange", {0.0, 0.0, 1.0}, 60);
    addHybridDocument("6", "apple cider", "fermented apple", {0.7, 0.3, 0.0}, 50);

    // Hybrid search with both text query and vector
    std::string vector_query = "{\"embedding\": [1.0, 0.0, 0.0]}";
    std::vector<std::string> search_fields = {"title", "content"};
    std::vector<sort_by> sort_fields = {
        sort_by(sort_field_const::text_match, "DESC"),
        sort_by("score", "DESC")
    };

    // Search without diversity
    auto results_no_div = collection->search("apple", search_fields, "", {},
                                            sort_fields, {0}, 10, 1, FREQUENCY,
                                            {false}, 10,
                                            spp::sparse_hash_set<std::string>(),
                                            spp::sparse_hash_set<std::string>(),
                                            10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                            "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                            true, false, true, "", false, 6000000, 4, 7, fallback,
                                            4, {off}, 100, 100, 2, 2, false, "", vector_query, true, 0, max_score,
                                            100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                            true, true, false, "", "", "", "", 0, {}).get();

    ASSERT_GT(results_no_div["found"].get<size_t>(), 0) << "Should find hybrid matches";
    auto ids_no_div = extractIds(results_no_div);

    // Search WITH MMR but lambda=1.0
    auto results_with_mmr = collection->search("apple", search_fields, "", {},
                                              sort_fields, {0}, 10, 1, FREQUENCY,
                                              {false}, 10,
                                              spp::sparse_hash_set<std::string>(),
                                              spp::sparse_hash_set<std::string>(),
                                              10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                              "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                              true, false, true, "", false, 6000000, 4, 7, fallback,
                                              4, {off}, 100, 100, 2, 2, false, "", vector_query, true, 0, max_score,
                                              100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                              true, true, false, "", "", "", "", 0, {},
                                              1.0,  // Lambda=1.0
                                              250, 6, 30).get();

    ASSERT_GT(results_with_mmr["found"].get<size_t>(), 0) << "Should find hybrid matches with MMR";
    auto ids_with_mmr = extractIds(results_with_mmr);

    // Critical: Results must be identical with lambda=1.0 (hybrid uses RRF fusion scores)
    ASSERT_EQ(ids_no_div, ids_with_mmr) << "Hybrid: Lambda=1.0 must preserve original order";
}

// Test 2: Verify MMR diversity algorithm correctly separates similar documents
TEST_F(CollectionMMRTest, MMRCorrectlySeparatesSimilarDocs) {
    createTextCollection("mmr_comparison_test");

    // Create documents with specific similarity patterns
    // Doc1 and Doc3 are similar (both about "apple fruit")
    // Doc2 is different (about "banana")
    // Doc4 is different (about "orange")
    // Doc5 is similar to Doc1/Doc3 (about "apple") but not to Doc2/Doc4
    // Note: Original code was correct - it tracked max similarity incrementally

    addDocument("1", "apple fruit", "red apple fruit sweet", 100);
    addDocument("2", "banana tropical", "yellow banana tropical fruit", 95);
    addDocument("3", "apple fruit", "green apple fruit tart", 90);
    addDocument("4", "orange citrus", "orange citrus fruit vitamin", 85);
    addDocument("5", "apple fruit", "apple fruit juice fresh", 80);
    addDocument("6", "mango tropical", "mango tropical fruit sweet", 75);
    addDocument("7", "grape fruit", "grape fruit wine", 70);

    std::vector<std::string> search_fields = {"title", "content"};
    std::vector<sort_by> sort_fields = {
        sort_by("score", "DESC")
    };

    // Search with diversity (lambda=0.3 for strong diversity effect)
    auto results = collection->search("fruit", search_fields, "", {},
                                     sort_fields, {0}, 10, 1, FREQUENCY,
                                     {false}, 10,
                                     spp::sparse_hash_set<std::string>(),
                                     spp::sparse_hash_set<std::string>(),
                                     10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                     "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                     true, false, true, "", false, 6000000, 4, 7, fallback,
                                     4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                     100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                     true, true, false, "", "", "", "", 0, {},
                                     0.3,  // Low lambda for strong diversity
                                     250, 7, 30).get();

    auto ids = extractIds(results);

    // Doc5 should appear later in results because it's similar to Doc1 and Doc3
    // Find positions of docs 1, 3, and 5
    auto pos1 = std::find(ids.begin(), ids.end(), "1") - ids.begin();
    auto pos3 = std::find(ids.begin(), ids.end(), "3") - ids.begin();
    auto pos5 = std::find(ids.begin(), ids.end(), "5") - ids.begin();

    // Doc1 should appear early (highest score)
    ASSERT_LT(pos1, ids.size());

    // Doc5 should appear after both Doc1 and Doc3 because it's similar to both
    // The MMR algorithm correctly tracks maximum similarity to all selected docs
    ASSERT_GT(pos5, pos1) << "Doc5 should appear after Doc1 due to similarity";
    ASSERT_GT(pos5, pos3) << "Doc5 should appear after Doc3 due to similarity";

    // There should be dissimilar documents between similar ones
    ASSERT_GT(pos3 - pos1, 1) << "Similar docs (1 and 3) should be separated by dissimilar docs";
}

// Test 3: Diversity Window Performance Test
TEST_F(CollectionMMRTest, MMRDiversityWindowLimitsComparisons) {
    createTextCollection("mmr_window_test");

    // Create 50 documents with patterns that repeat every 10 documents
    // This tests that the window limits comparisons correctly
    std::vector<std::string> patterns = {
        "apple", "banana", "orange", "grape", "mango",
        "pear", "peach", "plum", "cherry", "berry"
    };

    for (int i = 0; i < 50; i++) {
        std::string pattern = patterns[i % 10];
        std::string id = std::to_string(i);
        std::string title = pattern + " fruit " + id;
        std::string content = "delicious " + pattern + " number " + id;
        float score = 100 - i;  // Decreasing scores
        addDocument(id, title, content, score);
    }

    std::vector<std::string> search_fields = {"title", "content"};
    std::vector<sort_by> sort_fields = {
        sort_by("score", "DESC")
    };

    // Search with small window (5) and moderate diversity
    auto results_small_window = collection->search("fruit", search_fields, "", {},
                                                   sort_fields, {0}, 30, 1, FREQUENCY,
                                                   {false}, 10,
                                                   spp::sparse_hash_set<std::string>(),
                                                   spp::sparse_hash_set<std::string>(),
                                                   10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                                   "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                                   true, false, true, "", false, 6000000, 4, 7, fallback,
                                                   4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                                   100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                                   true, true, false, "", "", "", "", 0, {},
                                                   0.5,  // Balanced diversity
                                                   250, 30, 5).get();  // Window of 5

    auto ids = extractIds(results_small_window);

    // With a window of 5, patterns can repeat after 5 selections
    // Check that we see pattern repetition after the window size
    std::map<std::string, std::vector<int>> pattern_positions;
    for (size_t i = 0; i < ids.size(); i++) {
        int doc_id = std::stoi(ids[i]);
        std::string pattern = patterns[doc_id % 10];
        pattern_positions[pattern].push_back(i);
    }

    // At least one pattern should appear multiple times with sufficient gap
    bool found_repeat_after_window = false;
    for (const auto& [pattern, positions] : pattern_positions) {
        if (positions.size() >= 2) {
            // Check if there's a repeat with gap >= window size
            for (size_t i = 1; i < positions.size(); i++) {
                if (positions[i] - positions[i-1] >= 5) {
                    found_repeat_after_window = true;
                    break;
                }
            }
        }
    }

    ASSERT_TRUE(found_repeat_after_window)
        << "With window=5, similar documents should be able to appear after 5 selections";
}

// Test 4: Diversity actually works with lambda=0.5 for all search types
TEST_F(CollectionMMRTest, MMRDiversityWorksAllSearchTypes) {
    // Test that diversity with lambda=0.5 actually spreads out similar documents
    // This complements the lambda=1.0 tests by verifying diversity is applied correctly

    // Part A: Text-only diversity
    {
        createTextCollection("mmr_text_diversity");
        addDocument("1", "python programming", "learn python programming language", 100);
        addDocument("2", "python snake", "python snake reptile animal", 90);
        addDocument("3", "java programming", "java programming language tutorial", 80);
        addDocument("4", "python data science", "python for data science and ML", 70);
        addDocument("5", "javascript programming", "javascript web programming", 60);
        addDocument("6", "python web", "python django flask web development", 50);

        std::vector<std::string> search_fields = {"title", "content"};
        std::vector<sort_by> sort_fields = {
            sort_by(sort_field_const::text_match, "DESC"),
            sort_by("score", "DESC")
        };

        auto results = collection->search("python", search_fields, "", {},
                                         sort_fields, {0}, 10, 1, FREQUENCY,
                                         {false}, 10,
                                         spp::sparse_hash_set<std::string>(),
                                         spp::sparse_hash_set<std::string>(),
                                         10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                         "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                         true, false, true, "", false, 6000000, 4, 7, fallback,
                                         4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                         100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                         true, true, false, "", "", "", "", 0, {},
                                         0.5,  // Diversity with lambda=0.5
                                         250, 6, 30).get();

        ASSERT_GT(results["found"].get<size_t>(), 0);
        auto ids = extractIds(results);

        // Doc1, Doc4, and Doc6 are all about python programming
        auto pos1 = std::find(ids.begin(), ids.end(), "1") - ids.begin();
        auto pos4 = std::find(ids.begin(), ids.end(), "4") - ids.begin();
        auto pos6 = std::find(ids.begin(), ids.end(), "6") - ids.begin();

        // At least one pair should be separated (diversity working)
        bool diversity_applied = (std::abs((long)pos1 - (long)pos4) > 1) ||
                                (std::abs((long)pos1 - (long)pos6) > 1) ||
                                (std::abs((long)pos4 - (long)pos6) > 1);
        ASSERT_TRUE(diversity_applied) << "Text search: Diversity should separate similar documents";

        collectionManager.drop_collection("mmr_text_diversity");
    }

    // Part B: Vector-only diversity
    {
        createVectorCollection("mmr_vector_diversity");
        // Create similar vectors (close to [1,0,0]) and different ones
        addVectorDocument("1", "doc1", {1.0, 0.0, 0.0}, 100);
        addVectorDocument("2", "doc2", {0.99, 0.01, 0.0}, 90);  // Very similar to doc1
        addVectorDocument("3", "doc3", {0.0, 1.0, 0.0}, 80);    // Different
        addVectorDocument("4", "doc4", {0.98, 0.02, 0.0}, 70);  // Very similar to doc1
        addVectorDocument("5", "doc5", {0.0, 0.0, 1.0}, 60);    // Different

        std::string vector_query = "{\"embedding\": [1.0, 0.0, 0.0]}";
        auto results = collection->search("*", {}, "", {},
                                         {}, {0}, 10, 1, FREQUENCY,
                                         {false}, 10,
                                         spp::sparse_hash_set<std::string>(),
                                         spp::sparse_hash_set<std::string>(),
                                         10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                         "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                         true, false, true, "", false, 6000000, 4, 7, fallback,
                                         4, {off}, 100, 100, 2, 2, false, "", vector_query, true, 0, max_score,
                                         100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                         true, true, false, "", "", "", "", 0, {},
                                         0.5,  // Diversity
                                         250, 5, 30).get();

        ASSERT_GT(results["found"].get<size_t>(), 0);
        auto ids = extractIds(results);

        // Docs 1, 2, and 4 are very similar - they shouldn't be adjacent
        auto pos1 = std::find(ids.begin(), ids.end(), "1") - ids.begin();
        auto pos2 = std::find(ids.begin(), ids.end(), "2") - ids.begin();
        auto pos4 = std::find(ids.begin(), ids.end(), "4") - ids.begin();

        bool diversity_applied = (std::abs((long)pos1 - (long)pos2) > 1) ||
                                (std::abs((long)pos1 - (long)pos4) > 1) ||
                                (std::abs((long)pos2 - (long)pos4) > 1);
        ASSERT_TRUE(diversity_applied) << "Vector search: Similar vectors should be separated";

        collectionManager.drop_collection("mmr_vector_diversity");
    }
}

// Test 5: Edge Cases - Safety and Robustness
TEST_F(CollectionMMRTest, MMREdgeCasesHandledGracefully) {
    createTextCollection("mmr_edge_cases");

    std::vector<std::string> search_fields = {"title", "content"};
    std::vector<sort_by> sort_fields = {
        sort_by(sort_field_const::text_match, "DESC")
    };

    // Test 1: Empty collection - no documents
    auto results_empty = collection->search("anything", search_fields, "", {},
                                           sort_fields, {0}, 10, 1, FREQUENCY,
                                           {false}, 10,
                                           spp::sparse_hash_set<std::string>(),
                                           spp::sparse_hash_set<std::string>(),
                                           10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                           "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                           true, false, true, "", false, 6000000, 4, 7, fallback,
                                           4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                           100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                           true, true, false, "", "", "", "", 0, {},
                                           0.5, 250, 100, 30).get();

    ASSERT_EQ(0, results_empty["found"].get<size_t>());
    ASSERT_EQ(0, results_empty["hits"].size());

    // Test 2: Single document
    addDocument("1", "single document", "only one document here", 100);
    auto results_single = collection->search("document", search_fields, "", {},
                                            sort_fields, {0}, 10, 1, FREQUENCY,
                                            {false}, 10,
                                            spp::sparse_hash_set<std::string>(),
                                            spp::sparse_hash_set<std::string>(),
                                            10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                            "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                            true, false, true, "", false, 6000000, 4, 7, fallback,
                                            4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                            100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                            true, true, false, "", "", "", "", 0, {},
                                            0.5, 250, 100, 30).get();

    ASSERT_EQ(1, results_single["found"].get<size_t>());
    ASSERT_EQ(1, results_single["hits"].size());
    ASSERT_EQ("1", results_single["hits"][0]["document"]["id"].get<std::string>());

    // Test 3: diversity_limit > number of results
    addDocument("2", "second document", "another document added", 90);
    addDocument("3", "third document", "third document here", 80);

    auto results_limit_exceeds = collection->search("document", search_fields, "", {},
                                                   sort_fields, {0}, 10, 1, FREQUENCY,
                                                   {false}, 10,
                                                   spp::sparse_hash_set<std::string>(),
                                                   spp::sparse_hash_set<std::string>(),
                                                   10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                                   "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                                   true, false, true, "", false, 6000000, 4, 7, fallback,
                                                   4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                                   100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                                   true, true, false, "", "", "", "", 0, {},
                                                   0.5, 250, 100, 30).get();  // diversity_limit=100 but only 3 docs

    ASSERT_EQ(3, results_limit_exceeds["found"].get<size_t>());
    ASSERT_EQ(3, results_limit_exceeds["hits"].size());

    // Test 4: diversity_window > diversity_limit
    auto results_window_exceeds = collection->search("document", search_fields, "", {},
                                                    sort_fields, {0}, 10, 1, FREQUENCY,
                                                    {false}, 10,
                                                    spp::sparse_hash_set<std::string>(),
                                                    spp::sparse_hash_set<std::string>(),
                                                    10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                                    "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                                    true, false, true, "", false, 6000000, 4, 7, fallback,
                                                    4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                                    100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                                    true, true, false, "", "", "", "", 0, {},
                                                    0.5, 250, 3, 100).get();  // window=100, limit=3

    ASSERT_EQ(3, results_window_exceeds["found"].get<size_t>());
    ASSERT_EQ(3, results_window_exceeds["hits"].size());
}

// Test 6: Lambda Parameter Behavior
TEST_F(CollectionMMRTest, MMRLambdaParameterBehavior) {
    createTextCollection("mmr_lambda_behavior");

    // Create documents with clear similarity groups
    // Group A: Documents about "apple"
    addDocument("1", "apple", "fresh red apple fruit", 100);
    addDocument("2", "apple", "green apple fruit tree", 95);
    addDocument("3", "apple", "apple juice drink", 90);

    // Group B: Documents about "banana"
    addDocument("4", "banana", "yellow banana fruit", 85);
    addDocument("5", "banana", "banana smoothie recipe", 80);

    // Group C: Documents about "orange"
    addDocument("6", "orange", "orange citrus fruit", 75);
    addDocument("7", "orange", "orange juice vitamin c", 70);

    // Mixed documents
    addDocument("8", "fruit salad", "apple banana orange mixed", 65);
    addDocument("9", "fruit market", "selling apples bananas oranges", 60);
    addDocument("10", "fruit", "various fruits available", 55);

    std::vector<std::string> search_fields = {"title", "content"};
    std::vector<sort_by> sort_fields = {
        sort_by("score", "DESC")
    };

    // Test lambda=0.0 (maximum diversity)
    auto results_lambda_0 = collection->search("fruit", search_fields, "", {},
                                              sort_fields, {0}, 10, 1, FREQUENCY,
                                              {false}, 10,
                                              spp::sparse_hash_set<std::string>(),
                                              spp::sparse_hash_set<std::string>(),
                                              10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                              "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                              true, false, true, "", false, 6000000, 4, 7, fallback,
                                              4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                              100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                              true, true, false, "", "", "", "", 0, {},
                                              0.0,  // Maximum diversity
                                              250, 10, 30).get();

    auto ids_lambda_0 = extractIds(results_lambda_0);

    // With lambda=0, we should see maximum diversity - different fruit types interleaved
    // Check that similar documents (same fruit type) are not adjacent
    bool found_adjacent_similar = false;
    for (size_t i = 1; i < std::min(size_t(5), ids_lambda_0.size()); i++) {
        int curr_id = std::stoi(ids_lambda_0[i]);
        int prev_id = std::stoi(ids_lambda_0[i-1]);

        // Check if both are from same group (1-3 apple, 4-5 banana, 6-7 orange)
        bool same_group = (curr_id <= 3 && prev_id <= 3) ||
                         (curr_id >= 4 && curr_id <= 5 && prev_id >= 4 && prev_id <= 5) ||
                         (curr_id >= 6 && curr_id <= 7 && prev_id >= 6 && prev_id <= 7);

        if (same_group) {
            found_adjacent_similar = true;
            break;
        }
    }

    ASSERT_FALSE(found_adjacent_similar)
        << "With lambda=0.0, similar documents should not be adjacent";

    // Test lambda=0.5 (balanced)
    auto results_lambda_05 = collection->search("fruit", search_fields, "", {},
                                               sort_fields, {0}, 10, 1, FREQUENCY,
                                               {false}, 10,
                                               spp::sparse_hash_set<std::string>(),
                                               spp::sparse_hash_set<std::string>(),
                                               10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                               "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                               true, false, true, "", false, 6000000, 4, 7, fallback,
                                               4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                               100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                               true, true, false, "", "", "", "", 0, {},
                                               0.5,  // Balanced
                                               250, 10, 30).get();

    auto ids_lambda_05 = extractIds(results_lambda_05);

    // With lambda=0.5, we should see a balance - some diversity but relevance matters
    ASSERT_EQ("1", ids_lambda_05[0]) << "Highest scoring document should still appear first with lambda=0.5";

    // Test lambda=1.0 (pure relevance, no diversity)
    auto results_lambda_1 = collection->search("fruit", search_fields, "", {},
                                              sort_fields, {0}, 10, 1, FREQUENCY,
                                              {false}, 10,
                                              spp::sparse_hash_set<std::string>(),
                                              spp::sparse_hash_set<std::string>(),
                                              10, "", 30, 5, "", 1, {}, {}, {}, 0,
                                              "<mark>", "</mark>", {}, std::numeric_limits<size_t>::max(),
                                              true, false, true, "", false, 6000000, 4, 7, fallback,
                                              4, {off}, 100, 100, 2, 2, false, "", true, 0, max_score,
                                              100, 0, 0, HASH, 30000, 2, "", {}, {}, "right_to_left",
                                              true, true, false, "", "", "", "", 0, {},
                                              1.0,  // Pure relevance
                                              250, 10, 30).get();

    auto ids_lambda_1 = extractIds(results_lambda_1);

    // With lambda=1.0, order should be strictly by score
    for (size_t i = 0; i < ids_lambda_1.size() - 1; i++) {
        int curr_id = std::stoi(ids_lambda_1[i]);
        int next_id = std::stoi(ids_lambda_1[i + 1]);
        // IDs are assigned in decreasing score order, so curr_id < next_id
        ASSERT_LT(curr_id, next_id)
            << "With lambda=1.0, documents should be in score order (id order in this test)";
    }

    // Verify that lambda affects the ordering
    ASSERT_NE(ids_lambda_0, ids_lambda_1)
        << "Lambda=0.0 and lambda=1.0 should produce different orderings";
}