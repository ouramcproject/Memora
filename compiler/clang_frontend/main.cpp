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
#include <unordered_set>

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

    llvm::json::Object output;
    output["engine"] = "Memora Clang Frontend";
    output["clang_ast_analysis"] = true;
    output["records"] = std::move(Records);
    output["fields"] = std::move(Fields);
    output["functions"] = std::move(Functions);
    output["variables"] = std::move(Variables);
    output["namespaces"] = std::move(Namespaces);
    output["inheritance"] = std::move(Inheritance);
    output["templates"] = std::move(Templates);
    output["compiler_configurations"] = std::move(CompilerConfigurations);

    llvm::outs() << llvm::formatv(
        "{0:2}\n",
        llvm::json::Value(std::move(output))
    );

    return result;
}
