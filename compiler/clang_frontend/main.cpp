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
#include <functional>
#include <unordered_set>
#include <queue>

#include <cstdint>
#include <map>
#include <set>
#include <iostream>
#include <fstream>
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
    std::string graphJsonOutput;
    std::string graphDotOutput;
    std::string graphNamespace;
    std::string graphRelationship;
    std::string graphQueryName;
    std::string graphPathFrom;
    std::string graphPathTo;
    std::string graphRoot;
    int graphDepth = -1;
    std::string graphDirection = "both";

    for (int i = 1; i < argc; ++i) {
        std::string argument = argv[i];

        if (argument == "--help" || argument == "-h") {
            std::cout
                << "Usage:\n"
                << "  memora_analyze <source.cpp> [more.cpp ...]\n"
                << "  memora_analyze --compdb <build-dir> "
                   "<source.cpp> [more.cpp ...]\n"
                << "  --graph-query <qualified-name>\n"
                << "  --graph-path-from <qualified-name>\n"
                << "  --graph-path-to <qualified-name>\n"
                << "  --graph-relationship <inherits|contains|points_to|references|all>\n"
                << "  --graph-root <qualified-name>\n"
                << "  --graph-depth <number>\n"
                << "  --graph-direction <incoming|outgoing|both>\n";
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


        if (argument == "--graph-json-out") {
            if (i + 1 >= argc || !graphJsonOutput.empty()) {
                std::cerr << "Error: --graph-json-out requires one output file.\n";
                return 1;
            }
            graphJsonOutput = argv[++i];
            continue;
        }

        if (argument == "--graph-dot-out") {
            if (i + 1 >= argc || !graphDotOutput.empty()) {
                std::cerr << "Error: --graph-dot-out requires one output file.\n";
                return 1;
            }
            graphDotOutput = argv[++i];
            continue;
        }

        if (argument == "--graph-query") {
            if (i + 1 >= argc || !graphQueryName.empty()) {
                std::cerr << "Error: --graph-query requires one qualified type name.\\n";
                return 1;
            }
            graphQueryName = argv[++i];
            continue;
        }

        if (argument == "--graph-path-from") {
            if (i + 1 >= argc || !graphPathFrom.empty()) {
                std::cerr << "Error: --graph-path-from requires one qualified type name.\\n";
                return 1;
            }
            graphPathFrom = argv[++i];
            if (graphPathFrom.empty()) {
                std::cerr << "Error: --graph-path-from cannot be empty.\\n";
                return 1;
            }
            continue;
        }

        if (argument == "--graph-path-to") {
            if (i + 1 >= argc || !graphPathTo.empty()) {
                std::cerr << "Error: --graph-path-to requires one qualified type name.\\n";
                return 1;
            }
            graphPathTo = argv[++i];
            if (graphPathTo.empty()) {
                std::cerr << "Error: --graph-path-to cannot be empty.\\n";
                return 1;
            }
            continue;
        }

        if (argument == "--graph-relationship") {
            if (i + 1 >= argc || !graphRelationship.empty()) {
                std::cerr
                    << "Error: --graph-relationship requires one relationship name.\n";
                return 1;
            }

            graphRelationship = argv[++i];

            if (graphRelationship != "inherits" &&
                graphRelationship != "contains" &&
                graphRelationship != "points_to" &&
                graphRelationship != "references" &&
                graphRelationship != "all") {
                std::cerr
                    << "Error: unsupported graph relationship: "
                    << graphRelationship << "\n";
                return 1;
            }

            continue;
        }

        if (argument == "--graph-root") {
            if (i + 1 >= argc || !graphRoot.empty()) {
                std::cerr << "Error: --graph-root requires one qualified name.\n";
                return 1;
            }
            graphRoot = argv[++i];
            continue;
        }

        if (argument == "--graph-depth") {
            if (i + 1 >= argc || graphDepth != -1) {
                std::cerr << "Error: --graph-depth requires one non-negative integer.\n";
                return 1;
            }

            const std::string value = argv[++i];
            try {
                size_t consumed = 0;
                int parsed = std::stoi(value, &consumed);
                if (consumed != value.size() || parsed < 0)
                    throw std::invalid_argument("invalid depth");
                graphDepth = parsed;
            } catch (const std::exception&) {
                std::cerr << "Error: graph depth must be a non-negative integer.\n";
                return 1;
            }
            continue;
        }

        if (argument == "--graph-direction") {
            if (i + 1 >= argc || graphDirection != "both") {
                std::cerr << "Error: --graph-direction requires one direction.\n";
                return 1;
            }

            graphDirection = argv[++i];
            if (graphDirection != "incoming" &&
                graphDirection != "outgoing" &&
                graphDirection != "both") {
                std::cerr << "Error: unsupported graph direction: "
                          << graphDirection << "\n";
                return 1;
            }
            continue;
        }

        if (argument == "--graph-namespace") {
            if (i + 1 >= argc || !graphNamespace.empty()) {
                std::cerr << "Error: --graph-namespace requires one namespace name.\n";
                return 1;
            }
            graphNamespace = argv[++i];
            continue;
        }

        sourceFiles.push_back(argument);
    }

    if (!graphRelationship.empty() &&
        graphJsonOutput.empty() && graphDotOutput.empty()) {
        std::cerr
            << "Error: --graph-relationship requires --graph-json-out "
               "or --graph-dot-out.\n";
        return 1;
    }

    if (!graphNamespace.empty() &&
        graphJsonOutput.empty() && graphDotOutput.empty()) {
        std::cerr
            << "Error: --graph-namespace requires --graph-json-out "
               "or --graph-dot-out.\\n";
        return 1;
    }

    if ((!graphRoot.empty() || graphDepth != -1 ||
         graphDirection != "both") &&
        graphJsonOutput.empty() && graphDotOutput.empty()) {
        std::cerr
            << "Error: graph root, depth, and direction options require "
               "--graph-json-out or --graph-dot-out.\n";
        return 1;
    }

    if (graphRoot.empty() &&
        (graphDepth != -1 || graphDirection != "both")) {
        std::cerr
            << "Error: --graph-depth and --graph-direction require --graph-root.\n";
        return 1;
    }

    if (graphPathFrom.empty() != graphPathTo.empty()) {
        std::cerr
            << "Error: --graph-path-from and --graph-path-to must be provided together.\\n";
        return 1;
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


    // Detect circular dependencies between record types using Tarjan's SCC algorithm.
    std::map<std::string, std::string> recordNamesById;
    std::map<std::string, std::set<std::string>> recordAdjacency;

    for (const auto& nodeValue : TypeNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        auto name = node->getString("name");
        auto kind = node->getString("kind");

        if (id && name && kind && *kind == "record") {
            recordNamesById[id->str()] = name->str();
            recordAdjacency[id->str()];
        }
    }

    for (const auto& dependencyValue : TypeDependencies) {
        const auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");

        if (!sourceId || !targetId)
            continue;

        if (recordNamesById.count(sourceId->str()) &&
            recordNamesById.count(targetId->str())) {
            recordAdjacency[sourceId->str()].insert(targetId->str());
        }
    }

    std::map<std::string, int64_t> discoveryIndex;
    std::map<std::string, int64_t> lowLink;
    std::set<std::string> onStack;
    std::vector<std::string> tarjanStack;
    std::vector<std::vector<std::string>> circularComponents;

    int64_t nextDiscoveryIndex = 0;

    std::function<void(const std::string&)> strongConnect;

    strongConnect = [&](const std::string& nodeId) {
        discoveryIndex[nodeId] = nextDiscoveryIndex;
        lowLink[nodeId] = nextDiscoveryIndex;
        ++nextDiscoveryIndex;

        tarjanStack.push_back(nodeId);
        onStack.insert(nodeId);

        for (const auto& neighbor : recordAdjacency[nodeId]) {
            if (!discoveryIndex.count(neighbor)) {
                strongConnect(neighbor);
                lowLink[nodeId] = std::min(
                    lowLink[nodeId], lowLink[neighbor]
                );
            } else if (onStack.count(neighbor)) {
                lowLink[nodeId] = std::min(
                    lowLink[nodeId], discoveryIndex[neighbor]
                );
            }
        }

        if (lowLink[nodeId] != discoveryIndex[nodeId])
            return;

        std::vector<std::string> component;

        while (!tarjanStack.empty()) {
            std::string member = tarjanStack.back();
            tarjanStack.pop_back();
            onStack.erase(member);
            component.push_back(member);

            if (member == nodeId)
                break;
        }

        const bool selfLoop =
            component.size() == 1 &&
            recordAdjacency[nodeId].count(nodeId) != 0;

        if (component.size() > 1 || selfLoop) {
            std::sort(component.begin(), component.end());
            circularComponents.push_back(std::move(component));
        }
    };

    for (const auto& entry : recordNamesById) {
        if (!discoveryIndex.count(entry.first))
            strongConnect(entry.first);
    }

    // Stable ordering makes reports and regression tests reproducible.
    std::sort(
        circularComponents.begin(),
        circularComponents.end(),
        [](const auto& left, const auto& right) {
            return left.front() < right.front();
        }
    );

    llvm::json::Array circularDependencies;

    for (size_t index = 0; index < circularComponents.size(); ++index) {
        llvm::json::Object cycle;
        llvm::json::Array members;

        cycle["cycle_id"] =
            std::string("cycle_") + std::to_string(index + 1);

        for (const auto& memberId : circularComponents[index]) {
            llvm::json::Object member;
            member["id"] = memberId;
            member["name"] = recordNamesById.at(memberId);
            members.push_back(std::move(member));
        }

        cycle["member_count"] =
            static_cast<int64_t>(circularComponents[index].size());
        cycle["members"] = std::move(members);

        circularDependencies.push_back(std::move(cycle));
    }


    // Dependency impact analysis: calculate all reachable dependencies
    // and dependents for every node in the unified graph.
    std::map<std::string, std::string> impactNodeNames;
    std::map<std::string, std::string> impactNodeKinds;
    std::map<std::string, std::set<std::string>> impactOutgoing;
    std::map<std::string, std::set<std::string>> impactIncoming;

    for (const auto& nodeValue : TypeNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        auto name = node->getString("name");
        auto kind = node->getString("kind");

        if (!id || !name || !kind)
            continue;

        impactNodeNames[id->str()] = name->str();
        impactNodeKinds[id->str()] = kind->str();

        impactOutgoing[id->str()];
        impactIncoming[id->str()];
    }

    for (const auto& dependencyValue : TypeDependencies) {
        const auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");

        if (!sourceId || !targetId)
            continue;

        if (!impactNodeNames.count(sourceId->str()) ||
            !impactNodeNames.count(targetId->str()))
            continue;

        impactOutgoing[sourceId->str()].insert(targetId->str());
        impactIncoming[targetId->str()].insert(sourceId->str());
    }

    auto findReachableNodes = [](
        const std::string& start,
        const std::map<std::string, std::set<std::string>>& adjacency) {

        std::set<std::string> visited;
        std::vector<std::string> pending;

        visited.insert(start);
        pending.push_back(start);

        while (!pending.empty()) {
            const std::string current = pending.back();
            pending.pop_back();

            auto neighbors = adjacency.find(current);
            if (neighbors == adjacency.end())
                continue;

            for (const auto& neighbor : neighbors->second) {
                if (visited.insert(neighbor).second)
                    pending.push_back(neighbor);
            }
        }

        // The starting node is not its own dependent or dependency.
        visited.erase(start);
        return visited;
    };

    struct ImpactedNode {
        std::string id;
        std::string name;
        std::string kind;
        int64_t directDependents;
        int64_t transitiveDependents;
        int64_t transitiveDependencies;
    };

    std::vector<ImpactedNode> impactRanking;

    int64_t maximumImpact = 0;
    int64_t totalImpact = 0;

    for (auto& nodeValue : TypeNodes) {
        auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        auto name = node->getString("name");
        auto kind = node->getString("kind");

        if (!id || !name || !kind)
            continue;

        const std::string nodeId = id->str();

        const auto dependents =
            findReachableNodes(nodeId, impactIncoming);

        const auto dependencies =
            findReachableNodes(nodeId, impactOutgoing);

        const int64_t directDependents =
            static_cast<int64_t>(impactIncoming[nodeId].size());

        const int64_t transitiveDependentCount =
            static_cast<int64_t>(dependents.size());

        const int64_t transitiveDependencyCount =
            static_cast<int64_t>(dependencies.size());

        (*node)["direct_dependents"] = directDependents;
        (*node)["transitive_dependents"] = transitiveDependentCount;
        (*node)["transitive_dependencies"] = transitiveDependencyCount;

        // Impact score measures the number of other graph nodes
        // reachable by following reverse dependency relationships.
        (*node)["change_impact_score"] = transitiveDependentCount;

        maximumImpact = std::max(
            maximumImpact, transitiveDependentCount
        );
        totalImpact += transitiveDependentCount;

        impactRanking.push_back({
            nodeId,
            name->str(),
            kind->str(),
            directDependents,
            transitiveDependentCount,
            transitiveDependencyCount
        });
    }

    std::sort(
        impactRanking.begin(),
        impactRanking.end(),
        [](const ImpactedNode& left, const ImpactedNode& right) {
            if (left.transitiveDependents != right.transitiveDependents)
                return left.transitiveDependents >
                       right.transitiveDependents;

            return left.name < right.name;
        }
    );

    llvm::json::Array mostImpactedTypes;

    const size_t impactLimit =
        std::min<size_t>(10, impactRanking.size());

    for (size_t index = 0; index < impactLimit; ++index) {
        const auto& entry = impactRanking[index];

        llvm::json::Object item;
        item["rank"] = static_cast<int64_t>(index + 1);
        item["id"] = entry.id;
        item["name"] = entry.name;
        item["kind"] = entry.kind;
        item["direct_dependents"] = entry.directDependents;
        item["transitive_dependents"] = entry.transitiveDependents;
        item["transitive_dependencies"] = entry.transitiveDependencies;
        item["change_impact_score"] = entry.transitiveDependents;

        mostImpactedTypes.push_back(std::move(item));
    }

    const double averageImpact =
        impactRanking.empty()
            ? 0.0
            : static_cast<double>(totalImpact) /
                  static_cast<double>(impactRanking.size());

    llvm::json::Object relationshipSummary;

    for (const auto& entry : relationshipCounts)
        relationshipSummary[entry.first] = entry.second;

    // Calculate weakly connected components using an undirected graph.
    std::map<std::string, std::set<std::string>> undirectedAdjacency;

    for (const auto& nodeValue : TypeNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        if (id)
            undirectedAdjacency[id->str()];
    }

    for (const auto& dependencyValue : TypeDependencies) {
        const auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");

        if (!sourceId || !targetId)
            continue;

        const std::string source = sourceId->str();
        const std::string target = targetId->str();

        if (undirectedAdjacency.count(source) &&
            undirectedAdjacency.count(target)) {
            undirectedAdjacency[source].insert(target);
            undirectedAdjacency[target].insert(source);
        }
    }

    std::map<std::string, int64_t> componentIds;
    int64_t componentCount = 0;
    int64_t largestComponentSize = 0;

    for (const auto& entry : undirectedAdjacency) {
        const std::string& startNode = entry.first;

        if (componentIds.count(startNode))
            continue;

        std::vector<std::string> pending;
        pending.push_back(startNode);
        componentIds[startNode] = componentCount;

        int64_t componentSize = 0;

        while (!pending.empty()) {
            const std::string current = pending.back();
            pending.pop_back();
            ++componentSize;

            for (const auto& neighbor : undirectedAdjacency.at(current)) {
                if (componentIds.count(neighbor))
                    continue;

                componentIds[neighbor] = componentCount;
                pending.push_back(neighbor);
            }
        }

        largestComponentSize =
            std::max(largestComponentSize, componentSize);
        ++componentCount;
    }

    for (auto& nodeValue : TypeNodes) {
        auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        if (!id)
            continue;

        auto component = componentIds.find(id->str());
        if (component != componentIds.end())
            (*node)["component_id"] = component->second;
    }


    // Calculate strongly connected components across the complete directed graph.
    std::map<std::string, std::set<std::string>> directedAdjacency;
    std::map<std::string, std::pair<std::string, std::string>> nodeMetadata;

    for (const auto& nodeValue : TypeNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        if (!id)
            continue;

        const std::string nodeId = id->str();
        const std::string name =
            node->getString("name")
                ? node->getString("name")->str()
                : nodeId;
        const std::string kind =
            node->getString("kind")
                ? node->getString("kind")->str()
                : "unknown";

        directedAdjacency[nodeId];
        nodeMetadata[nodeId] = {name, kind};
    }

    for (const auto& dependencyValue : TypeDependencies) {
        const auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");

        if (!sourceId || !targetId)
            continue;

        const std::string source = sourceId->str();
        const std::string target = targetId->str();

        if (directedAdjacency.count(source) &&
            directedAdjacency.count(target)) {
            directedAdjacency[source].insert(target);
        }
    }

    std::map<std::string, int64_t> fullGraphDiscoveryIndex;
    std::map<std::string, int64_t> fullGraphLowLink;
    std::set<std::string> fullGraphOnTarjanStack;
    std::vector<std::string> fullGraphTarjanStack;
    std::vector<std::vector<std::string>> strongComponents;
    int64_t fullGraphNextDiscoveryIndex = 0;

    std::function<void(const std::string&)> fullGraphStrongConnect =
        [&](const std::string& nodeId) {
            fullGraphDiscoveryIndex[nodeId] = fullGraphNextDiscoveryIndex;
            fullGraphLowLink[nodeId] = fullGraphNextDiscoveryIndex;
            ++fullGraphNextDiscoveryIndex;

            fullGraphTarjanStack.push_back(nodeId);
            fullGraphOnTarjanStack.insert(nodeId);

            for (const auto& neighbor : directedAdjacency.at(nodeId)) {
                if (!fullGraphDiscoveryIndex.count(neighbor)) {
                    fullGraphStrongConnect(neighbor);
                    fullGraphLowLink[nodeId] = std::min(
                        fullGraphLowLink[nodeId], fullGraphLowLink[neighbor]
                    );
                } else if (fullGraphOnTarjanStack.count(neighbor)) {
                    fullGraphLowLink[nodeId] = std::min(
                        fullGraphLowLink[nodeId], fullGraphDiscoveryIndex[neighbor]
                    );
                }
            }

            if (fullGraphLowLink[nodeId] == fullGraphDiscoveryIndex[nodeId]) {
                std::vector<std::string> component;

                while (!fullGraphTarjanStack.empty()) {
                    std::string member = fullGraphTarjanStack.back();
                    fullGraphTarjanStack.pop_back();
                    fullGraphOnTarjanStack.erase(member);
                    component.push_back(member);

                    if (member == nodeId)
                        break;
                }

                std::sort(component.begin(), component.end());
                strongComponents.push_back(std::move(component));
            }
        };

    for (const auto& entry : directedAdjacency) {
        if (!fullGraphDiscoveryIndex.count(entry.first))
            fullGraphStrongConnect(entry.first);
    }

    // Stable component numbering independent of traversal completion order.
    std::sort(
        strongComponents.begin(),
        strongComponents.end(),
        [](const auto& left, const auto& right) {
            return left.front() < right.front();
        }
    );

    std::map<std::string, int64_t> strongComponentIds;
    int64_t cyclicComponentCount = 0;
    int64_t largestStrongComponentSize = 0;
    llvm::json::Array stronglyConnectedComponents;

    for (size_t index = 0; index < strongComponents.size(); ++index) {
        const auto& component = strongComponents[index];
        const int64_t componentId = static_cast<int64_t>(index);

        bool isCyclic = component.size() > 1;

        llvm::json::Array members;

        for (const auto& memberId : component) {
            strongComponentIds[memberId] = componentId;

            if (directedAdjacency.at(memberId).count(memberId))
                isCyclic = true;

            llvm::json::Object member;
            member["id"] = memberId;
            member["name"] = nodeMetadata.at(memberId).first;
            member["kind"] = nodeMetadata.at(memberId).second;
            members.push_back(std::move(member));
        }

        llvm::json::Object componentObject;
        componentObject["component_id"] = componentId;
        componentObject["member_count"] =
            static_cast<int64_t>(component.size());
        componentObject["is_cyclic"] = isCyclic;
        componentObject["members"] = std::move(members);

        stronglyConnectedComponents.push_back(
            std::move(componentObject)
        );

        if (isCyclic)
            ++cyclicComponentCount;

        largestStrongComponentSize = std::max(
            largestStrongComponentSize,
            static_cast<int64_t>(component.size())
        );
    }

    for (auto& nodeValue : TypeNodes) {
        auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        if (!id)
            continue;

        auto component = strongComponentIds.find(id->str());
        if (component != strongComponentIds.end())
            (*node)["strong_component_id"] = component->second;
    }

    // Calculate graph topology metrics using unique directed connections.
    int64_t isolatedNodeCount = 0;
    int64_t outgoingOnlyNodeCount = 0;
    int64_t incomingOnlyNodeCount = 0;
    int64_t connectedNodeCount = 0;

    std::set<std::pair<std::string, std::string>> uniqueConnections;

    for (const auto& dependencyValue : TypeDependencies) {
        const auto* dependency = dependencyValue.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");

        if (sourceId && targetId &&
            sourceId->str() != targetId->str()) {
            uniqueConnections.emplace(
                sourceId->str(), targetId->str()
            );
        }
    }

    for (const auto& nodeValue : TypeNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        if (!id)
            continue;

        const std::string nodeId = id->str();

        const int64_t incoming =
            incomingCounts.count(nodeId)
                ? incomingCounts.at(nodeId)
                : 0;

        const int64_t outgoing =
            outgoingCounts.count(nodeId)
                ? outgoingCounts.at(nodeId)
                : 0;

        if (incoming == 0 && outgoing == 0)
            ++isolatedNodeCount;
        else if (incoming == 0)
            ++outgoingOnlyNodeCount;
        else if (outgoing == 0)
            ++incomingOnlyNodeCount;

        if (incoming > 0 || outgoing > 0)
            ++connectedNodeCount;
    }

    const double nodeCount =
        static_cast<double>(TypeNodes.size());

    const double possibleConnections =
        nodeCount * (nodeCount - 1.0);

    const double graphDensity =
        possibleConnections > 0.0
            ? static_cast<double>(uniqueConnections.size()) /
                  possibleConnections
            : 0.0;

    llvm::json::Object graphSummary;
    graphSummary["node_count"] = static_cast<int64_t>(TypeNodes.size());
    graphSummary["edge_count"] =
        static_cast<int64_t>(TypeDependencies.size());
    graphSummary["isolated_node_count"] = isolatedNodeCount;
    graphSummary["outgoing_only_node_count"] = outgoingOnlyNodeCount;
    graphSummary["incoming_only_node_count"] = incomingOnlyNodeCount;
    graphSummary["connected_node_count"] = connectedNodeCount;
    graphSummary["unique_connection_count"] =
        static_cast<int64_t>(uniqueConnections.size());
    graphSummary["graph_density"] = graphDensity;
    graphSummary["connected_component_count"] = componentCount;
    graphSummary["largest_component_size"] = largestComponentSize;
    graphSummary["strongly_connected_component_count"] =
        static_cast<int64_t>(strongComponents.size());
    graphSummary["cyclic_component_count"] = cyclicComponentCount;
    graphSummary["largest_strong_component_size"] =
        largestStrongComponentSize;
    graphSummary["strongly_connected_components"] =
        std::move(stronglyConnectedComponents);
    graphSummary["missing_source_nodes"] = missingSourceNodes;
    graphSummary["missing_target_nodes"] = missingTargetNodes;
    graphSummary["integrity_status"] =
        (missingSourceNodes == 0 && missingTargetNodes == 0)
            ? "valid"
            : "incomplete";
    graphSummary["relationships"] = std::move(relationshipSummary);
    graphSummary["most_coupled_types"] = std::move(mostCoupledTypes);
    graphSummary["circular_dependency_count"] =
        static_cast<int64_t>(circularDependencies.size());
    graphSummary["circular_dependencies"] =
        std::move(circularDependencies);
    graphSummary["most_impacted_types"] = std::move(mostImpactedTypes);
    graphSummary["maximum_change_impact_score"] = maximumImpact;
    graphSummary["average_change_impact_score"] = averageImpact;
    graphSummary["maximum_coupling_score"] = maximumCoupling;
    graphSummary["average_coupling_score"] = averageCoupling;



    // Namespace-aware selection for standalone architecture exports.
    // An empty namespace means export the complete graph.
    auto matchesGraphNamespace = [&](const std::string& name) {
        if (graphNamespace.empty())
            return true;

        if (name == graphNamespace)
            return true;

        const std::string prefix = graphNamespace + "::";
        return name.compare(0, prefix.size(), prefix) == 0;
    };

    std::set<std::string> exportedNodeIds;

    for (const auto& nodeValue : TypeNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        auto name = node->getString("name");

        if (id && name && matchesGraphNamespace(name->str()))
            exportedNodeIds.insert(id->str());
    }

    // Root-based, depth-limited architecture graph traversal.
    // Traversal uses the selected relationship filter and namespace.
    if (!graphRoot.empty()) {
        std::string rootId;

        for (const auto& entry : impactNodeNames) {
            if (entry.second == graphRoot) {
                rootId = entry.first;
                break;
            }
        }

        if (rootId.empty()) {
            std::cerr << "Error: graph root type not found: "
                      << graphRoot << "\n";
            return 1;
        }

        if (!matchesGraphNamespace(graphRoot)) {
            std::cerr
                << "Error: graph root is outside the selected namespace: "
                << graphRoot << "\n";
            return 1;
        }

        std::map<std::string, std::set<std::string>> traversalAdjacency;

        for (const auto& entry : impactNodeNames) {
            if (matchesGraphNamespace(entry.second))
                traversalAdjacency[entry.first];
        }

        for (const auto& edgeValue : TypeDependencies) {
            const auto* edge = edgeValue.getAsObject();
            if (!edge)
                continue;

            auto sourceId = edge->getString("source_type_id");
            auto targetId = edge->getString("target_type_id");
            auto relationship = edge->getString("relationship");

            if (!sourceId || !targetId || !relationship)
                continue;

            if (!traversalAdjacency.count(sourceId->str()) ||
                !traversalAdjacency.count(targetId->str()))
                continue;

            if (!graphRelationship.empty() &&
                graphRelationship != "all" &&
                relationship->str() != graphRelationship)
                continue;

            if (graphDirection == "outgoing" ||
                graphDirection == "both") {
                traversalAdjacency[sourceId->str()].insert(targetId->str());
            }

            if (graphDirection == "incoming" ||
                graphDirection == "both") {
                traversalAdjacency[targetId->str()].insert(sourceId->str());
            }
        }

        std::map<std::string, int> distances;
        std::vector<std::string> pending;

        distances[rootId] = 0;
        pending.push_back(rootId);

        size_t cursor = 0;
        while (cursor < pending.size()) {
            const std::string current = pending[cursor++];
            const int currentDepth = distances.at(current);

            if (graphDepth >= 0 && currentDepth >= graphDepth)
                continue;

            for (const auto& neighbor : traversalAdjacency[current]) {
                if (distances.count(neighbor))
                    continue;

                distances[neighbor] = currentDepth + 1;
                pending.push_back(neighbor);
            }
        }

        std::set<std::string> rootNodeIds;
        for (const auto& entry : distances)
            rootNodeIds.insert(entry.first);

        for (auto it = exportedNodeIds.begin();
             it != exportedNodeIds.end();) {
            if (!rootNodeIds.count(*it))
                it = exportedNodeIds.erase(it);
            else
                ++it;
        }

        if (!exportedNodeIds.count(rootId)) {
            std::cerr << "Error: graph root was excluded from the export.\n";
            return 1;
        }
    }

    // Standalone Memora graph export.
    auto relationshipMatchesExport = [&](const llvm::json::Object& edge) {
        if (graphRelationship.empty() || graphRelationship == "all")
            return true;

        auto relationship = edge.getString("relationship");
        return relationship && *relationship == graphRelationship;
    };

    if (!graphJsonOutput.empty()) {
        llvm::json::Object graphExport;
        llvm::json::Array exportNodes;
        llvm::json::Array exportEdges;

        for (const auto& nodeValue : TypeNodes) {
            const auto* node = nodeValue.getAsObject();
            if (!node)
                continue;

            auto id = node->getString("id");
            auto name = node->getString("name");
            auto kind = node->getString("kind");

            if (!id || !name || !kind)
                continue;

            if (exportedNodeIds.find(id->str()) == exportedNodeIds.end())
                continue;

            llvm::json::Object exportedNode;
            exportedNode["id"] = id->str();
            exportedNode["name"] = name->str();
            exportedNode["kind"] = kind->str();

            if (auto count = node->getInteger("source_file_count"))
                exportedNode["source_file_count"] = *count;

            if (auto score = node->getInteger("coupling_score"))
                exportedNode["coupling_score"] = *score;

            if (auto score = node->getInteger("change_impact_score"))
                exportedNode["change_impact_score"] = *score;

            exportNodes.push_back(std::move(exportedNode));
        }

        for (const auto& edgeValue : TypeDependencies) {
            const auto* edge = edgeValue.getAsObject();
            if (!edge)
                continue;

            auto sourceId = edge->getString("source_type_id");
            auto targetId = edge->getString("target_type_id");
            auto relationship = edge->getString("relationship");

            if (!sourceId || !targetId || !relationship)
                continue;

            if (exportedNodeIds.find(sourceId->str()) == exportedNodeIds.end() ||
                exportedNodeIds.find(targetId->str()) == exportedNodeIds.end())
                continue;

            if (!relationshipMatchesExport(*edge))
                continue;

            llvm::json::Object exportedEdge;
            exportedEdge["source"] = sourceId->str();
            exportedEdge["target"] = targetId->str();
            exportedEdge["relationship"] = relationship->str();

            if (const auto* location = edge->getObject("location")) {
                llvm::json::Object sourceLocation;

                if (auto sourceFile = location->getString("file"))
                    sourceLocation["file"] = sourceFile->str();

                if (auto line = location->getInteger("line"))
                    sourceLocation["line"] = *line;

                if (auto column = location->getInteger("column"))
                    sourceLocation["column"] = *column;

                exportedEdge["source_location"] =
                    std::move(sourceLocation);
            }

            exportEdges.push_back(std::move(exportedEdge));
        }

        graphExport["schema_version"] = 1;
        graphExport["format"] = "memora-dependency-graph";
        graphExport["namespace_filter"] = graphNamespace;
        graphExport["relationship_filter"] = graphRelationship.empty() ? "all" : graphRelationship;
        graphExport["root_filter"] = graphRoot;
        graphExport["depth_limit"] = graphDepth;
        graphExport["direction_filter"] = graphDirection;
        graphExport["filtered"] = !graphNamespace.empty();
        graphExport["node_count"] = static_cast<int64_t>(exportNodes.size());
        graphExport["edge_count"] = static_cast<int64_t>(exportEdges.size());
        graphExport["nodes"] = std::move(exportNodes);
        graphExport["edges"] = std::move(exportEdges);

        std::ofstream file(graphJsonOutput);
        if (!file) {
            std::cerr << "Error: cannot open JSON export file: "
                      << graphJsonOutput << "\n";
            return 1;
        }

        file << llvm::formatv(
            "{0:2}\n",
            llvm::json::Value(std::move(graphExport))
        ).str();

        if (!file) {
            std::cerr << "Error: failed writing JSON export file.\n";
            return 1;
        }
    }


    if (!graphDotOutput.empty()) {
        auto escapeDot = [](const std::string& value) {
            std::string result;

            for (char c : value) {
                switch (c) {
                    case '\\': result += "\\\\"; break;
                    case '"':  result += "\\\""; break;
                    case '\n': result += "\\n"; break;
                    case '\r': break;
                    default:   result += c; break;
                }
            }

            return result;
        };

        auto nodeShape = [](const std::string& kind) -> const char* {
            if (kind == "class" || kind == "record")
                return "box";
            if (kind == "struct")
                return "component";
            if (kind == "function" || kind == "method")
                return "ellipse";
            if (kind == "variable" || kind == "field")
                return "note";
            if (kind == "namespace")
                return "folder";
            if (kind == "enum")
                return "hexagon";
            return "oval";
        };

        auto nodeColor = [](const std::string& kind) -> const char* {
            if (kind == "class" || kind == "record")
                return "lightblue";
            if (kind == "struct")
                return "lightcyan";
            if (kind == "function" || kind == "method")
                return "lightgoldenrod";
            if (kind == "variable" || kind == "field")
                return "lightgrey";
            if (kind == "namespace")
                return "lavender";
            if (kind == "enum")
                return "honeydew";
            return "white";
        };

        auto edgeStyle = [](const std::string& relationship)
            -> const char* {
            if (relationship == "inherits")
                return "bold";
            if (relationship == "contains")
                return "solid";
            if (relationship == "points_to" ||
                relationship == "returns_pointer_to")
                return "dashed";
            if (relationship == "references" ||
                relationship == "returns_reference_to")
                return "dotted";
            return "solid";
        };

        std::ofstream file(graphDotOutput);
        if (!file) {
            std::cerr << "Error: cannot open DOT export file: "
                      << graphDotOutput << "\n";
            return 1;
        }

        file << "digraph MemoraArchitecture {\n";
        file << "  graph ["
                "label=\"Memora Architecture Graph\", "
                "labelloc=\"t\", "
                "rankdir=\"LR\", "
                "bgcolor=\"white\", "
                "fontname=\"Helvetica\", "
                "fontsize=20, "
                "nodesep=0.65, "
                "ranksep=1.0, "
                "pad=0.35, "
                "overlap=false, "
                "splines=true"
                "];\n";

        file << "  node ["
                "style=\"filled,rounded\", "
                "fontname=\"Helvetica\", "
                "fontsize=10, "
                "color=\"#455A64\", "
                "penwidth=1.3, "
                "margin=\"0.16,0.10\""
                "];\n";

        file << "  edge ["
                "fontname=\"Helvetica\", "
                "fontsize=9, "
                "color=\"#607D8B\", "
                "fontcolor=\"#37474F\", "
                "arrowsize=0.8"
                "];\n";

        // Export entity nodes with semantic shapes and colors.
        for (const auto& nodeValue : TypeNodes) {
            const auto* node = nodeValue.getAsObject();
            if (!node)
                continue;

            auto id = node->getString("id");
            auto name = node->getString("name");
            auto kind = node->getString("kind");

            if (!id || !name || !kind)
                continue;

            if (exportedNodeIds.find(id->str()) == exportedNodeIds.end())
                continue;

            file << "  \"" << escapeDot(id->str()) << "\" ["
                 << "label=\"" << escapeDot(name->str()) << "\\n"
                 << escapeDot(kind->str()) << "\", "
                 << "shape=\"" << nodeShape(kind->str()) << "\", "
                 << "fillcolor=\"" << nodeColor(kind->str()) << "\", "
                 << "tooltip=\"" << escapeDot(name->str()) << "\"";

            if (auto count = node->getInteger("source_file_count")) {
                file << ", xlabel=\""
                     << *count << " source file(s)\"";
            }

            file << "];\n";
        }

        // Export relationships with different visual line styles.
        for (const auto& edgeValue : TypeDependencies) {
            const auto* edge = edgeValue.getAsObject();
            if (!edge)
                continue;

            auto sourceId = edge->getString("source_type_id");
            auto targetId = edge->getString("target_type_id");
            auto relationship = edge->getString("relationship");

            if (!sourceId || !targetId || !relationship)
                continue;

            if (exportedNodeIds.find(sourceId->str()) == exportedNodeIds.end() ||
                exportedNodeIds.find(targetId->str()) == exportedNodeIds.end())
                continue;

            if (!relationshipMatchesExport(*edge))
                continue;

            file << "  \"" << escapeDot(sourceId->str())
                 << "\" -> \"" << escapeDot(targetId->str())
                 << "\" ["
                 << "label=\"" << escapeDot(relationship->str()) << "\", "
                 << "style=\"" << edgeStyle(relationship->str()) << "\"";

            if (const auto* location = edge->getObject("location")) {
                std::string tooltip;

                if (auto sourceFile = location->getString("file"))
                    tooltip = sourceFile->str();

                if (auto line = location->getInteger("line")) {
                    if (!tooltip.empty())
                        tooltip += ":";
                    tooltip += std::to_string(*line);
                }

                if (auto column = location->getInteger("column")) {
                    tooltip += ":" + std::to_string(*column);
                }

                if (!tooltip.empty())
                    file << ", tooltip=\"" << escapeDot(tooltip) << "\"";
            }

            if (relationship->str() == "inherits") {
                file << ", color=\"#1565C0\", penwidth=2.0";
            } else if (relationship->str() == "contains") {
                file << ", color=\"#2E7D32\", penwidth=1.6";
            } else if (relationship->str() == "points_to" ||
                       relationship->str() == "returns_pointer_to") {
                file << ", color=\"#EF6C00\"";
            } else if (relationship->str() == "references" ||
                       relationship->str() == "returns_reference_to") {
                file << ", color=\"#7B1FA2\"";
            }

            file << "];\n";
        }

        file << "}\n";

        if (!file) {
            std::cerr << "Error: failed writing DOT export file.\n";
            return 1;
        }
    }


    // Optional qualified-name dependency graph query.
    // Reuses the analyzer's existing adjacency and impact calculations.
    llvm::json::Object graphQuery;

    if (!graphQueryName.empty()) {
        graphQuery["query"] = graphQueryName;
        graphQuery["found"] = false;

        std::string matchedId;

        for (const auto& nodeValue : TypeNodes) {
            const auto* node = nodeValue.getAsObject();
            if (!node)
                continue;

            auto name = node->getString("name");
            auto id = node->getString("id");

            if (!name || !id || name->str() != graphQueryName)
                continue;

            matchedId = id->str();
            graphQuery["found"] = true;
            graphQuery["id"] = matchedId;
            graphQuery["name"] = name->str();

            if (auto kind = node->getString("kind"))
                graphQuery["kind"] = kind->str();

            if (auto count = node->getInteger("source_file_count"))
                graphQuery["source_file_count"] = *count;

            if (auto score = node->getInteger("incoming_dependencies"))
                graphQuery["incoming_dependencies"] = *score;

            if (auto score = node->getInteger("outgoing_dependencies"))
                graphQuery["outgoing_dependencies"] = *score;

            if (auto score = node->getInteger("coupling_score"))
                graphQuery["coupling_score"] = *score;

            if (auto score = node->getInteger("change_impact_score"))
                graphQuery["change_impact_score"] = *score;

            break;
        }

        if (!matchedId.empty()) {
            auto namesFor = [&](const std::set<std::string>& ids) {
                llvm::json::Array result;

                for (const auto& id : ids) {
                    auto found = impactNodeNames.find(id);
                    if (found != impactNodeNames.end())
                        result.push_back(found->second);
                }

                return result;
            };

            graphQuery["direct_dependencies"] =
                namesFor(impactOutgoing[matchedId]);

            graphQuery["direct_dependents"] =
                namesFor(impactIncoming[matchedId]);

            graphQuery["transitive_dependencies"] =
                namesFor(findReachableNodes(matchedId, impactOutgoing));

            graphQuery["transitive_dependents"] =
                namesFor(findReachableNodes(matchedId, impactIncoming));

            bool inCircularDependency = false;
            llvm::json::Array circularMembers;

            for (const auto& component : circularComponents) {
                if (std::find(
                        component.begin(), component.end(), matchedId
                    ) == component.end()) {
                    continue;
                }

                inCircularDependency = true;

                for (const auto& memberId : component) {
                    auto found = recordNamesById.find(memberId);
                    if (found != recordNamesById.end())
                        circularMembers.push_back(found->second);
                }

                break;
            }

            graphQuery["in_circular_dependency"] = inCircularDependency;
            graphQuery["circular_component"] = std::move(circularMembers);
        }
    }


    // Explain the shortest directed dependency path between two qualified types.
    llvm::json::Object graphPath;

    if (!graphPathFrom.empty() && !graphPathTo.empty()) {
        graphPath["from"] = graphPathFrom;
        graphPath["to"] = graphPathTo;
        graphPath["found"] = false;

        std::map<std::string, std::string> namesById;

        for (const auto& nodeValue : TypeNodes) {
            const auto* node = nodeValue.getAsObject();
            if (!node)
                continue;

            auto id = node->getString("id");
            auto name = node->getString("name");

            if (id && name)
                namesById[id->str()] = name->str();
        }

        auto fromIt = nodeIds.find(graphPathFrom);
        auto toIt = nodeIds.find(graphPathTo);

        const bool sourceFound = fromIt != nodeIds.end();
        const bool targetFound = toIt != nodeIds.end();

        graphPath["source_found"] = sourceFound;
        graphPath["target_found"] = targetFound;

        if (!sourceFound || !targetFound) {
            graphPath["status"] = "endpoint_not_found";
        } else {
            // Keep edge indexes so parallel relationships and source locations
            // are not lost during traversal.
            std::map<std::string, std::vector<size_t>> adjacency;

            for (size_t i = 0; i < TypeDependencies.size(); ++i) {
                const auto* edge = TypeDependencies[i].getAsObject();
                if (!edge)
                    continue;

                auto source = edge->getString("source_type_id");
                auto target = edge->getString("target_type_id");

                if (source && target)
                    adjacency[source->str()].push_back(i);
            }

            const std::string sourceId = fromIt->second;
            const std::string targetId = toIt->second;

            std::queue<std::string> pending;
            std::set<std::string> visited;

            // child ID -> (parent ID, dependency-edge index)
            std::map<std::string, std::pair<std::string, size_t>> parent;

            pending.push(sourceId);
            visited.insert(sourceId);

            while (!pending.empty() && !visited.count(targetId)) {
                std::string current = pending.front();
                pending.pop();

                for (size_t edgeIndex : adjacency[current]) {
                    const auto* edge =
                        TypeDependencies[edgeIndex].getAsObject();

                    if (!edge)
                        continue;

                    auto next = edge->getString("target_type_id");

                    if (!next || visited.count(next->str()))
                        continue;

                    const std::string nextId = next->str();

                    visited.insert(nextId);
                    parent[nextId] = {current, edgeIndex};
                    pending.push(nextId);
                }
            }

            if (!visited.count(targetId)) {
                graphPath["status"] = "no_path";
            } else {
                std::vector<std::string> reversedNodes;
                std::vector<size_t> reversedEdges;

                std::string current = targetId;
                reversedNodes.push_back(current);

                while (current != sourceId) {
                    auto it = parent.find(current);

                    if (it == parent.end())
                        break;

                    reversedEdges.push_back(it->second.second);
                    current = it->second.first;
                    reversedNodes.push_back(current);
                }

                std::reverse(reversedNodes.begin(), reversedNodes.end());
                std::reverse(reversedEdges.begin(), reversedEdges.end());

                llvm::json::Array pathNodes;

                for (const auto& id : reversedNodes) {
                    llvm::json::Object node;
                    node["id"] = id;

                    auto name = namesById.find(id);
                    if (name != namesById.end())
                        node["name"] = name->second;

                    pathNodes.push_back(std::move(node));
                }

                llvm::json::Array pathEdges;

                for (size_t edgeIndex : reversedEdges) {
                    const auto* edge =
                        TypeDependencies[edgeIndex].getAsObject();

                    if (!edge)
                        continue;

                    llvm::json::Object pathEdge;

                    auto source = edge->getString("source_type");
                    auto target = edge->getString("target_type");
                    auto relationship = edge->getString("relationship");

                    if (source)
                        pathEdge["source"] = source->str();

                    if (target)
                        pathEdge["target"] = target->str();

                    if (relationship)
                        pathEdge["relationship"] = relationship->str();

                    if (const auto* location =
                            edge->getObject("location")) {
                        llvm::json::Object copiedLocation;

                        if (auto file = location->getString("file"))
                            copiedLocation["file"] = file->str();

                        if (auto line = location->getInteger("line"))
                            copiedLocation["line"] = *line;

                        if (auto column = location->getInteger("column"))
                            copiedLocation["column"] = *column;

                        pathEdge["location"] =
                            std::move(copiedLocation);
                    }

                    pathEdges.push_back(std::move(pathEdge));
                }

                graphPath["found"] = true;
                graphPath["status"] = "found";
                graphPath["path_length"] =
                    static_cast<int64_t>(reversedEdges.size());
                graphPath["nodes"] = std::move(pathNodes);
                graphPath["edges"] = std::move(pathEdges);
            }
        }
    }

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
    if (!graphQueryName.empty())
        output["graph_query"] = std::move(graphQuery);
    if (!graphPathFrom.empty() && !graphPathTo.empty())
        output["graph_path"] = std::move(graphPath);
    output["inheritance"] = std::move(Inheritance);
    output["templates"] = std::move(Templates);
    output["compiler_configurations"] = std::move(CompilerConfigurations);

    llvm::outs() << llvm::formatv(
        "{0:2}\n",
        llvm::json::Value(std::move(output))
    );

    return result;
}
