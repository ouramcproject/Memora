#include <clang/AST/ASTConsumer.h>
#include <clang/AST/Decl.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/RecordLayout.h>
#include <clang/Basic/SourceManager.h>
#include <clang/Basic/LangStandard.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendActions.h>
#include <clang/Tooling/Tooling.h>
#include <clang/Tooling/CompilationDatabase.h>
#include <clang/Tooling/JSONCompilationDatabase.h>

#include <llvm/Support/FormatVariadic.h>
#include <llvm/Support/JSON.h>
#include <algorithm>
#include <unordered_set>

#include <cstdint>
#include <map>
#include <set>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

llvm::json::Array Records;
llvm::json::Array Fields;
llvm::json::Array Functions;
llvm::json::Array Variables;
llvm::json::Array Namespaces;
llvm::json::Array Inheritance;
llvm::json::Array TypeDependencies;
llvm::json::Array Templates;
llvm::json::Array CompilerConfigurations;

std::unordered_set<std::string> SeenRecords;
std::unordered_set<std::string> SeenFields;
std::unordered_set<std::string> SeenFunctions;
std::unordered_set<std::string> SeenVariables;
std::unordered_set<std::string> SeenNamespaces;

llvm::json::Object sourceLocation(
    clang::SourceLocation location,
    const clang::SourceManager& sourceManager) {

    llvm::json::Object result;

    if (location.isInvalid()) {
        return result;
    }

    auto presumed = sourceManager.getPresumedLoc(
        sourceManager.getExpansionLoc(location)
    );

    if (presumed.isValid()) {
        result["file"] = presumed.getFilename();
        result["line"] = static_cast<int64_t>(presumed.getLine());
        result["column"] = static_cast<int64_t>(presumed.getColumn());
    }

    return result;
}

class MemoraVisitor
    : public clang::RecursiveASTVisitor<MemoraVisitor> {

public:
    explicit MemoraVisitor(clang::ASTContext& context)
        : context(context),
          sourceManager(context.getSourceManager()) {}

    bool VisitRecordDecl(clang::RecordDecl* declaration) {

        if (!declaration->isCompleteDefinition() ||
            declaration->isImplicit() ||
            declaration->getNameAsString().empty()) {
            return true;
        }

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        if (!SeenRecords.insert(
                sourceKey(declaration->getLocation())).second) {
            return true;
        }

        std::string kind;

        if (declaration->isClass()) {
            kind = "class";
        } else if (declaration->isStruct()) {
            kind = "struct";
        } else if (declaration->isUnion()) {
            kind = "union";
        } else {
            kind = "record";
        }

        llvm::json::Object item;
        item["name"] = declaration->getQualifiedNameAsString();
        item["kind"] = kind;

        // Layout metadata for frontend consumers.
        item["layout_status"] = "unavailable";
        item["layout_target_specific"] = false;

        // Dependent template records have no concrete layout yet.
        if (declaration->isCompleteDefinition() &&
            !declaration->getTypeForDecl()->isDependentType()) {
            const clang::ASTRecordLayout& recordLayout =
                context.getASTRecordLayout(declaration);

            item["layout_status"] = "available";
            item["layout_target_specific"] = true;

            item["size_bytes"] = static_cast<int64_t>(
                recordLayout.getSize().getQuantity()
            );
            item["alignment_bytes"] = static_cast<int64_t>(
                recordLayout.getAlignment().getQuantity()
            );
        }

        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        Records.push_back(std::move(item));
        return true;
    }

    bool VisitNamespaceDecl(clang::NamespaceDecl* declaration) {

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        std::string key = sourceKey(declaration->getLocation());

        if (!SeenNamespaces.insert(key).second) {
            return true;
        }

        llvm::json::Object item;
        item["name"] = declaration->getNameAsString();
        item["qualified_name"] = declaration->getQualifiedNameAsString();
        item["is_anonymous"] = declaration->isAnonymousNamespace();
        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        Namespaces.push_back(std::move(item));
        return true;
    }

    bool VisitCXXRecordDecl(clang::CXXRecordDecl* declaration) {

        if (!declaration->isThisDeclarationADefinition() ||
            declaration->isImplicit()) {
            return true;
        }

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        const bool hasConcreteLayout =
            declaration->isCompleteDefinition() &&
            !declaration->getTypeForDecl()->isDependentType();

        const clang::ASTRecordLayout* recordLayout = nullptr;

        if (hasConcreteLayout) {
            recordLayout = &context.getASTRecordLayout(declaration);
        }

        for (const auto& base : declaration->bases()) {
            llvm::json::Object item;
            item["derived_class"] =
                declaration->getQualifiedNameAsString();
            item["base_class"] = base.getType().getAsString();
            item["is_virtual"] = base.isVirtual();

            // Ordinary base-subobject offsets come from Clang's ABI layout.
            if (recordLayout && !base.isVirtual()) {
                const clang::CXXRecordDecl* baseDeclaration =
                    base.getType()->getAsCXXRecordDecl();

                if (baseDeclaration) {
                    const auto offset =
                        recordLayout->getBaseClassOffset(baseDeclaration);

                    item["base_offset_bytes"] =
                        static_cast<int64_t>(offset.getQuantity());
                }
            }

            item["location"] = sourceLocation(
                declaration->getLocation(), sourceManager
            );

            llvm::json::Object dependency;
        dependency["source_type"] =
            declaration->getQualifiedNameAsString();
        dependency["target_type"] = base.getType().getAsString();
        dependency["relationship"] = "inherits";
        dependency["is_virtual"] = base.isVirtual();
        dependency["location"] = sourceLocation(declaration->getLocation(), sourceManager);
        TypeDependencies.push_back(std::move(dependency));

        Inheritance.push_back(std::move(item));
        }

        return true;
    }

    bool VisitFieldDecl(clang::FieldDecl* declaration) {

        if (declaration->isImplicit()) {
            return true;
        }

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        if (!SeenFields.insert(
                sourceKey(declaration->getLocation())).second) {
            return true;
        }

        clang::QualType type = declaration->getType();

        llvm::json::Object item;
        item["name"] = declaration->getNameAsString();
        item["type"] = type.getAsString();
        item["parent"] =
            declaration->getParent()->getQualifiedNameAsString();
        item["is_pointer"] = type->isPointerType();
        item["is_reference"] = type->isReferenceType();

        const auto* parentRecord =
            llvm::dyn_cast<clang::RecordDecl>(
                declaration->getParent()
            );

        if (parentRecord && parentRecord->isCompleteDefinition() &&
            !parentRecord->getTypeForDecl()->isDependentType()) {
            const clang::ASTRecordLayout& recordLayout =
                context.getASTRecordLayout(parentRecord);

            unsigned fieldIndex = 0;

            for (const auto* parentField : parentRecord->fields()) {
                if (parentField == declaration) {
                    break;
                }
                ++fieldIndex;
            }

            const uint64_t offsetBits =
                recordLayout.getFieldOffset(fieldIndex);

            item["offset_bits"] = static_cast<int64_t>(offsetBits);
            item["is_bitfield"] = declaration->isBitField();

            if (declaration->isBitField()) {
                item["bit_width"] = static_cast<int64_t>(
                    declaration->getBitWidthValue(context)
                );
            } else {
                item["offset_bytes"] = static_cast<int64_t>(
                    offsetBits / 8
                );
            }
        }

        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        // Record composition dependency: Parent contains MemberType.
        const clang::RecordType* memberRecordType =
            declaration->getType()->getAs<clang::RecordType>();

        if (memberRecordType) {
            const clang::RecordDecl* memberRecord =
                memberRecordType->getDecl();

            if (memberRecord &&
                !sourceManager.isInSystemHeader(
                    sourceManager.getExpansionLoc(
                        memberRecord->getLocation()))) {

                llvm::json::Object dependency;
                dependency["source_type"] =
                    declaration->getParent()->getQualifiedNameAsString();
                dependency["target_type"] =
                    memberRecord->getQualifiedNameAsString();
                dependency["relationship"] = "contains";

                dependency["location"] = sourceLocation(declaration->getLocation(), sourceManager);

                TypeDependencies.push_back(std::move(dependency));
            }
        }

        // Pointer and reference dependencies between record types.
        {
            clang::QualType fieldType = declaration->getType();
            std::string relationship;

            if (fieldType->isPointerType()) {
                fieldType = fieldType->getPointeeType();
                relationship = "points_to";
            } else if (fieldType->isReferenceType()) {
                fieldType = fieldType->getPointeeType();
                relationship = "references";
            }

            if (!relationship.empty()) {
                fieldType = fieldType.getCanonicalType();

                if (const clang::RecordType* targetType =
                        fieldType->getAs<clang::RecordType>()) {
                    const clang::RecordDecl* target =
                        targetType->getDecl();

                    if (target &&
                        !sourceManager.isInSystemHeader(
                            sourceManager.getExpansionLoc(
                                target->getLocation()))) {
                        llvm::json::Object dependency;
                        dependency["source_type"] =
                            declaration->getParent()
                                ->getQualifiedNameAsString();
                        dependency["target_type"] =
                            target->getQualifiedNameAsString();
                        dependency["relationship"] = relationship;

                        dependency["location"] = sourceLocation(declaration->getLocation(), sourceManager);

                        TypeDependencies.push_back(
                            std::move(dependency)
                        );
                    }
                }
            }
        }

        Fields.push_back(std::move(item));
        return true;
    }

    bool VisitFunctionDecl(clang::FunctionDecl* declaration) {

        if (declaration->isImplicit() ||
            declaration->getNameAsString().empty()) {
            return true;
        }

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        if (!SeenFunctions.insert(
                sourceKey(declaration->getLocation())).second) {
            return true;
        }

        llvm::json::Array parameters;

        for (const auto* parameter : declaration->parameters()) {
            llvm::json::Object p;
            p["name"] = parameter->getNameAsString();
            p["type"] = parameter->getType().getAsString();
            p["is_pointer"] = parameter->getType()->isPointerType();
            p["is_reference"] = parameter->getType()->isReferenceType();
            parameters.push_back(std::move(p));
        }

        llvm::json::Object item;
        item["name"] = declaration->getQualifiedNameAsString();
        item["return_type"] = declaration->getReturnType().getAsString();
        item["parameters"] = std::move(parameters);
        item["is_method"] = llvm::isa<clang::CXXMethodDecl>(declaration);
        item["is_constructor"] =
            llvm::isa<clang::CXXConstructorDecl>(declaration);
        item["is_destructor"] =
            llvm::isa<clang::CXXDestructorDecl>(declaration);

        if (const auto* method =
                llvm::dyn_cast<clang::CXXMethodDecl>(declaration)) {
            item["is_virtual"] = method->isVirtual();
            item["is_pure_virtual"] = method->isPureVirtual();
        } else {
            item["is_virtual"] = false;
            item["is_pure_virtual"] = false;
        }
        item["is_definition"] = declaration->doesThisDeclarationHaveABody();
        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        // Function-to-type dependency relationships.
        {
            const std::string functionName =
                declaration->getQualifiedNameAsString();

            auto addFunctionTypeDependency =
                [&](clang::QualType type, const std::string& role) {
                    if (type.isNull())
                        return;

                    type = type.getCanonicalType();

                    std::string relationship = role;

                    if (type->isPointerType()) {
                        type = type->getPointeeType();
                        relationship += "_pointer_to";
                    } else if (type->isReferenceType()) {
                        type = type->getPointeeType();
                        relationship += "_reference_to";
                    }

                    type = type.getCanonicalType();

                    const clang::RecordType* recordType =
                        type->getAs<clang::RecordType>();

                    if (!recordType)
                        return;

                    const clang::RecordDecl* target =
                        recordType->getDecl();

                    if (!target ||
                        sourceManager.isInSystemHeader(
                            sourceManager.getExpansionLoc(
                                target->getLocation())))
                        return;

                    llvm::json::Object dependency;
                    dependency["source_type"] = functionName;
                    dependency["target_type"] =
                        target->getQualifiedNameAsString();
                    dependency["relationship"] = relationship;

                    dependency["location"] = sourceLocation(declaration->getLocation(), sourceManager);

                    TypeDependencies.push_back(
                        std::move(dependency)
                    );
                };

            addFunctionTypeDependency(
                declaration->getReturnType(), "returns"
            );

            for (const clang::ParmVarDecl* parameter :
                 declaration->parameters()) {
                addFunctionTypeDependency(
                    parameter->getType(), "accepts"
                );
            }
        }

        Functions.push_back(std::move(item));
        return true;
    }

    bool VisitClassTemplateDecl(
        clang::ClassTemplateDecl* declaration) {

        addTemplate(
            declaration,
            declaration->getTemplateParameters(),
            "class"
        );
        return true;
    }

    bool VisitFunctionTemplateDecl(
        clang::FunctionTemplateDecl* declaration) {

        addTemplate(
            declaration,
            declaration->getTemplateParameters(),
            "function"
        );
        return true;
    }

    bool VisitVarDecl(clang::VarDecl* declaration) {

        if (llvm::isa<clang::ParmVarDecl>(declaration) ||
            declaration->isImplicit() ||
            declaration->getNameAsString().empty()) {
            return true;
        }

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        if (!SeenVariables.insert(
                sourceKey(declaration->getLocation())).second) {
            return true;
        }

        clang::QualType type = declaration->getType();

        llvm::json::Object item;
        item["name"] = declaration->getNameAsString();
        item["qualified_name"] = declaration->getQualifiedNameAsString();
        item["type"] = type.getAsString();
        item["is_pointer"] = type->isPointerType();
        item["is_reference"] = type->isReferenceType();
        item["is_global"] = declaration->hasGlobalStorage();
        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        Variables.push_back(std::move(item));
        return true;
    }

private:
    std::string sourceKey(clang::SourceLocation location) const {
        location = sourceManager.getSpellingLoc(location);

        return sourceManager.getFilename(location).str() + ":" +
            std::to_string(sourceManager.getFileOffset(location));
    }

    void addTemplate(
        const clang::NamedDecl* declaration,
        const clang::TemplateParameterList* parameters,
        const char* templateKind) {

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return;
        }

        llvm::json::Array templateParameters;

        for (const auto* parameter : *parameters) {
            llvm::json::Object entry;
            entry["name"] = parameter->getNameAsString();

            if (llvm::isa<clang::TemplateTypeParmDecl>(parameter)) {
                entry["kind"] = "type";
            } else if (
                llvm::isa<clang::NonTypeTemplateParmDecl>(parameter)) {
                entry["kind"] = "non_type";
            } else {
                entry["kind"] = "template";
            }

            templateParameters.push_back(std::move(entry));
        }

        llvm::json::Object item;
        item["name"] = declaration->getQualifiedNameAsString();
        item["kind"] = templateKind;
        item["parameters"] = std::move(templateParameters);
        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        Templates.push_back(std::move(item));
    }

    clang::ASTContext& context;
    const clang::SourceManager& sourceManager;
};

class MemoraConsumer : public clang::ASTConsumer {

public:
    explicit MemoraConsumer(clang::ASTContext& context)
        : visitor(context) {}

    void HandleTranslationUnit(clang::ASTContext& context) override {
        visitor.TraverseDecl(context.getTranslationUnitDecl());
    }

private:
    MemoraVisitor visitor;
};

class MemoraAction : public clang::ASTFrontendAction {

public:
    std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(
        clang::CompilerInstance& compiler,
        llvm::StringRef inputFile) override {

        llvm::json::Object configuration;
        configuration["source"] = inputFile.str();

        const auto& languageOptions = compiler.getLangOpts();
        const auto& target = compiler.getTarget();

        configuration["language_standard"] =
            clang::LangStandard::getLangStandardForKind(
                languageOptions.LangStd
            ).getName();

        configuration["is_cpp"] = languageOptions.CPlusPlus;
        configuration["target_triple"] = target.getTriple().str();
        configuration["pointer_width_bits"] =
            static_cast<int64_t>(target.getPointerWidth(clang::LangAS::Default));

        CompilerConfigurations.push_back(
            std::move(configuration)
        );

        return std::make_unique<MemoraConsumer>(
            compiler.getASTContext()
        );
    }
};

} // namespace

int main(int argc, const char** argv) {

    std::string compdbDirectory;
    std::vector<std::string> sourceFiles;

    for (int i = 1; i < argc; ++i) {
        std::string argument = argv[i];

        if (argument == "--help" || argument == "-h") {
            std::cout
                << "Usage:\n"
                << "  memora_analyze <source.cpp> [more.cpp ...]\n"
                << "  memora_analyze --compdb <build-dir> "
                   "<source.cpp> [more.cpp ...]\n";
            return 0;
        }

        if (argument == "--compdb") {
            if (i + 1 >= argc || !compdbDirectory.empty()) {
                std::cerr << "Error: --compdb requires one build directory.\n";
                return 1;
            }

            compdbDirectory = argv[++i];
            continue;
        }

        sourceFiles.push_back(argument);
    }

    if (sourceFiles.empty()) {
        std::cerr
            << "Usage: memora_analyze [--compdb build-dir] "
               "<source.cpp> [more.cpp ...]\n";
        return 1;
    }

    std::unique_ptr<clang::tooling::CompilationDatabase> compilationDatabase;

    if (!compdbDirectory.empty()) {
        std::string error;

        auto database =
            clang::tooling::CompilationDatabase::loadFromDirectory(
                compdbDirectory,
                error
            );

        if (!database) {
            std::cerr << "Could not load compilation database from '"
                      << compdbDirectory << "': " << error << "\n";
            return 1;
        }

        compilationDatabase = std::move(database);
    } else {
        compilationDatabase =
            std::make_unique<clang::tooling::FixedCompilationDatabase>(
                ".", std::vector<std::string>{"-std=c++17"}
            );
    }

    clang::tooling::ClangTool tool(
        *compilationDatabase, sourceFiles
    );

    auto factory =
        clang::tooling::newFrontendActionFactory<MemoraAction>();

    int result = tool.run(factory.get());


    // Build a unified graph from Clang-discovered records, functions and edges.
    llvm::json::Array TypeNodes;
    std::map<std::string, std::string> nodeIds;
    std::map<std::string, int64_t> relationshipCounts;

    auto makeTypeId = [](const std::string& name) {
        uint64_t hash = 14695981039346656037ULL;

        for (unsigned char character : name) {
            hash ^= character;
            hash *= 1099511628211ULL;
        }

        return std::string("type_") + std::to_string(hash);
    };





    std::map<std::string, std::set<std::string>> recordSourceFiles;
    auto addNode = [&](const std::string& name,
                       const std::string& kind) {
        if (name.empty() || nodeIds.find(name) != nodeIds.end())
            return;

        std::string identity = name;
        llvm::json::Array sourceFiles;

        auto files = recordSourceFiles.find(name);
        if (files != recordSourceFiles.end()) {
            for (const auto& file : files->second) {
                identity += "|" + file;
                sourceFiles.push_back(file);
            }
        }

        std::string id = makeTypeId(identity);
        nodeIds.emplace(name, id);

        llvm::json::Object node;
        node["id"] = id;
        node["name"] = name;
        node["kind"] = kind;
        node["source_files"] = std::move(sourceFiles);
        node["source_file_count"] = static_cast<int64_t>(
            files == recordSourceFiles.end() ? 0 : files->second.size()
        );

        TypeNodes.push_back(std::move(node));
    };

    // Collect declaration source files before generating record identities.

    for (const auto& recordValue : Records) {
        const auto* record = recordValue.getAsObject();
        if (!record)
            continue;

        std::string name;

        if (auto qualified = record->getString("qualified_name"))
            name = qualified->str();
        else if (auto simple = record->getString("name"))
            name = simple->str();

        if (name.empty())
            continue;

        // Keep records even when source location information is unavailable.
        recordSourceFiles[name];

        if (const auto* location = record->getObject("location")) {
            if (auto file = location->getString("file"))
                recordSourceFiles[name].insert(file->str());
        }
    }

    for (const auto& entry : recordSourceFiles)
        addNode(entry.first, "record");

    // Register functions because function-to-type edges use functions as sources.
    for (const auto& functionValue : Functions) {
        const auto* function = functionValue.getAsObject();
        if (!function)
            continue;

        std::string name;

        if (auto qualified = function->getString("qualified_name"))
            name = qualified->str();
        else if (auto simple = function->getString("name"))
            name = simple->str();

        addNode(name, "function");
    }

    int64_t missingSourceNodes = 0;
    int64_t missingTargetNodes = 0;

    // Attach stable endpoint IDs to every collected dependency edge.

    // Resolve unqualified record names when the match is unambiguous.
    std::map<std::string, std::string> simpleRecordNames;
    std::set<std::string> ambiguousRecordNames;

    for (const auto& recordValue : Records) {
        const auto* record = recordValue.getAsObject();
        if (!record)
            continue;

        auto name = record->getString("name");
        if (!name)
            continue;

        std::string qualified = name->str();
        auto separator = qualified.rfind("::");

        if (separator == std::string::npos)
            continue;

        std::string simple = qualified.substr(separator + 2);

        if (ambiguousRecordNames.count(simple))
            continue;

        auto existing = simpleRecordNames.find(simple);

        if (existing == simpleRecordNames.end()) {
            simpleRecordNames.emplace(simple, qualified);
        } else if (existing->second != qualified) {
            simpleRecordNames.erase(existing);
            ambiguousRecordNames.insert(simple);
        }
    }

    for (auto& dependencyValue : TypeDependencies) {
        auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto target = dependency->getString("target_type");
        if (!target)
            continue;

        auto resolved = simpleRecordNames.find(target->str());

        if (resolved != simpleRecordNames.end())
            (*dependency)["target_type"] = resolved->second;
    }

    // Remove identical edges discovered through repeated translation units.
    std::set<std::string> seenDependencyEdges;
    llvm::json::Array uniqueDependencies;

    for (auto& dependencyValue : TypeDependencies) {
        auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        std::string key;

        auto append = [&](llvm::StringRef value) {
            key.append(value.data(), value.size());
            key.push_back('|');
        };

        if (auto value = dependency->getString("relationship"))
            append(*value);

        if (auto value = dependency->getString("source_type"))
            append(*value);

        if (auto value = dependency->getString("target_type"))
            append(*value);

        if (const auto* location = dependency->getObject("location")) {
            if (auto file = location->getString("file"))
                append(*file);

            if (auto line = location->getInteger("line"))
                key += std::to_string(*line);
        }

        if (seenDependencyEdges.insert(key).second)
            uniqueDependencies.push_back(std::move(dependencyValue));
    }

    TypeDependencies = std::move(uniqueDependencies);

    for (auto& dependencyValue : TypeDependencies) {
        auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto source = dependency->getString("source_type");
        auto target = dependency->getString("target_type");
        auto relationship = dependency->getString("relationship");

        if (!source || !target)
            continue;

        const std::string sourceName = source->str();
        const std::string targetName = target->str();

        if (nodeIds.find(sourceName) == nodeIds.end()) {
            ++missingSourceNodes;
            addNode(sourceName, "unresolved");
        }

        if (nodeIds.find(targetName) == nodeIds.end()) {
            ++missingTargetNodes;
            addNode(targetName, "unresolved");
        }

        (*dependency)["source_type_id"] = nodeIds.at(sourceName);
        (*dependency)["target_type_id"] = nodeIds.at(targetName);

        if (relationship)
            ++relationshipCounts[relationship->str()];
    }


    // Calculate graph coupling metrics from the resolved dependency edges.
    std::map<std::string, int64_t> incomingCounts;
    std::map<std::string, int64_t> outgoingCounts;

    for (const auto& dependencyValue : TypeDependencies) {
        const auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");

        if (!sourceId || !targetId)
            continue;

        ++outgoingCounts[sourceId->str()];
        ++incomingCounts[targetId->str()];
    }

    struct CoupledNode {
        std::string id;
        std::string name;
        std::string kind;
        int64_t incoming;
        int64_t outgoing;
        int64_t score;
    };

    std::vector<CoupledNode> rankedNodes;
    int64_t totalCoupling = 0;
    int64_t maximumCoupling = 0;

    for (auto& nodeValue : TypeNodes) {
        auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        auto name = node->getString("name");
        auto kind = node->getString("kind");

        if (!id || !name || !kind)
            continue;

        const int64_t incoming = incomingCounts[id->str()];
        const int64_t outgoing = outgoingCounts[id->str()];
        const int64_t score = incoming + outgoing;

        (*node)["incoming_dependencies"] = incoming;
        (*node)["outgoing_dependencies"] = outgoing;
        (*node)["coupling_score"] = score;

        totalCoupling += score;
        maximumCoupling = std::max(maximumCoupling, score);

        rankedNodes.push_back({
            id->str(),
            name->str(),
            kind->str(),
            incoming,
            outgoing,
            score
        });
    }

    // Highest coupling first; alphabetical order breaks ties consistently.
    std::sort(
        rankedNodes.begin(),
        rankedNodes.end(),
        [](const CoupledNode& left, const CoupledNode& right) {
            if (left.score != right.score)
                return left.score > right.score;
            return left.name < right.name;
        }
    );

    llvm::json::Array mostCoupledTypes;

    const size_t rankingLimit =
        std::min<size_t>(10, rankedNodes.size());

    for (size_t index = 0; index < rankingLimit; ++index) {
        const auto& entry = rankedNodes[index];

        llvm::json::Object ranked;
        ranked["rank"] = static_cast<int64_t>(index + 1);
        ranked["id"] = entry.id;
        ranked["name"] = entry.name;
        ranked["kind"] = entry.kind;
        ranked["incoming_dependencies"] = entry.incoming;
        ranked["outgoing_dependencies"] = entry.outgoing;
        ranked["coupling_score"] = entry.score;

        mostCoupledTypes.push_back(std::move(ranked));
    }

    const double averageCoupling =
        rankedNodes.empty()
            ? 0.0
            : static_cast<double>(totalCoupling) /
                  static_cast<double>(rankedNodes.size());

    llvm::json::Object relationshipSummary;

    for (const auto& entry : relationshipCounts)
        relationshipSummary[entry.first] = entry.second;

    llvm::json::Object graphSummary;
    graphSummary["node_count"] = static_cast<int64_t>(TypeNodes.size());
    graphSummary["edge_count"] =
        static_cast<int64_t>(TypeDependencies.size());
    graphSummary["missing_source_nodes"] = missingSourceNodes;
    graphSummary["missing_target_nodes"] = missingTargetNodes;
    graphSummary["integrity_status"] =
        (missingSourceNodes == 0 && missingTargetNodes == 0)
            ? "valid"
            : "incomplete";
    graphSummary["relationships"] = std::move(relationshipSummary);
    graphSummary["most_coupled_types"] = std::move(mostCoupledTypes);
    graphSummary["maximum_coupling_score"] = maximumCoupling;
    graphSummary["average_coupling_score"] = averageCoupling;


    llvm::json::Object output;
    output["engine"] = "Memora Clang Frontend";
    output["clang_ast_analysis"] = true;
    output["records"] = std::move(Records);
    output["fields"] = std::move(Fields);
    output["functions"] = std::move(Functions);
    output["variables"] = std::move(Variables);
    output["namespaces"] = std::move(Namespaces);
    output["type_nodes"] = std::move(TypeNodes);
    output["type_dependencies"] = std::move(TypeDependencies);
    output["dependency_graph"] = std::move(graphSummary);
output["inheritance"] = std::move(Inheritance);
    output["templates"] = std::move(Templates);
    output["compiler_configurations"] = std::move(CompilerConfigurations);

    llvm::outs() << llvm::formatv(
        "{0:2}\n",
        llvm::json::Value(std::move(output))
    );

    return result;
}
