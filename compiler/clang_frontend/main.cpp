#include <clang/AST/ASTConsumer.h>
#include <clang/AST/Decl.h>
#include <clang/AST/Expr.h>
#include <clang/AST/ExprCXX.h>
#include <clang/Lex/Lexer.h>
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
#include <unordered_map>
#include <queue>

#include <cstdint>
#include <map>
#include <set>
#include <iostream>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include <filesystem>

namespace {

llvm::json::Array Records;
llvm::json::Array Fields;
llvm::json::Array Functions;
llvm::json::Array FunctionComplexity;
llvm::json::Array FunctionCallEdges;
llvm::json::Array Variables;
llvm::json::Array AllocationEvents;
llvm::json::Array PointerEvents;
llvm::json::Array PointerRelationships;
llvm::json::Array PointerCallFlows;
llvm::json::Array PointerWarnings;

std::unordered_set<std::string> SeenPointerEvents;
std::unordered_set<std::string> SeenPointerRelationships;
std::unordered_set<std::string> SeenPointerCallFlows;
std::unordered_set<std::string> SeenPointerWarnings;
llvm::json::Array Namespaces;
llvm::json::Array Inheritance;
llvm::json::Array TypeDependencies;
llvm::json::Array Templates;
llvm::json::Array CompilerConfigurations;

std::unordered_set<std::string> SeenRecords;
std::unordered_set<std::string> SeenFields;
std::unordered_set<std::string> SeenFunctions;
std::unordered_set<std::string> SeenVariables;
std::unordered_set<std::string> SeenAllocationEvents;
std::unordered_set<std::string> SeenNamespaces;

llvm::json::Object sourceLocation(
    clang::SourceLocation location,
    const clang::SourceManager& sourceManager) {

    llvm::json::Object result;

    if (location.isInvalid()) {
        return result;
    }

    const clang::SourceLocation expansion =
        sourceManager.getExpansionLoc(location);

    if (expansion.isInvalid() ||
        sourceManager.isInSystemHeader(expansion)) {
        return result;
    }

    auto presumed = sourceManager.getPresumedLoc(expansion);

    if (presumed.isValid()) {
        const char* filename = presumed.getFilename();

        if (filename && *filename)
            result["file"] = std::string(filename);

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

            // Conservative padding analysis.
            // Only analyze ordinary, non-overlapping record layouts.
            item["padding_analysis_status"] = "unsupported_complex_layout";

            bool paddingSupported = !declaration->isUnion();

            if (const auto* cxxRecord =
                    llvm::dyn_cast<clang::CXXRecordDecl>(declaration)) {
                if (!cxxRecord->isStandardLayout() ||
                    cxxRecord->getNumBases() != 0) {
                    paddingSupported = false;
                }
            }

            int64_t internalPadding = 0;
            int64_t previousEnd = 0;
            bool hasFields = false;
            llvm::json::Array paddingRegions;

            if (paddingSupported) {
                unsigned fieldIndex = 0;

                for (const clang::FieldDecl* field : declaration->fields()) {
                    if (field->isBitField()) {
                        paddingSupported = false;
                        break;
                    }

                    clang::QualType fieldType = field->getType();

                    if (fieldType->isIncompleteType() ||
                        fieldType->isDependentType() ||
                        fieldType->isVariablyModifiedType()) {
                        paddingSupported = false;
                        break;
                    }

                    const int64_t offsetBits =
                        static_cast<int64_t>(
                            recordLayout.getFieldOffset(fieldIndex)
                        );

                    const int64_t fieldSize =
                        static_cast<int64_t>(
                            context.getTypeInfoInChars(fieldType)
                                .Width.getQuantity()
                        );

                    ++fieldIndex;

                    // Byte-level padding analysis requires byte-aligned fields.
                    if (offsetBits < 0 || offsetBits % 8 != 0 ||
                        fieldSize <= 0) {
                        paddingSupported = false;
                        break;
                    }

                    const int64_t offsetBytes = offsetBits / 8;
                    const int64_t fieldEnd = offsetBytes + fieldSize;
                    const int64_t recordSize =
                        static_cast<int64_t>(
                            recordLayout.getSize().getQuantity()
                        );

                    // Overlapping fields or unexpected layout: do not guess.
                    if (offsetBytes < previousEnd ||
                        fieldEnd > recordSize) {
                        paddingSupported = false;
                        break;
                    }

                    hasFields = true;

                    if (offsetBytes > previousEnd) {
                        const int64_t gap = offsetBytes - previousEnd;
                        internalPadding += gap;

                        llvm::json::Object region;
                        region["kind"] = "internal";
                        region["offset_bytes"] = previousEnd;
                        region["size_bytes"] = gap;
                        paddingRegions.push_back(std::move(region));
                    }

                    previousEnd = fieldEnd;
                }
            }

            if (paddingSupported && hasFields) {
                const int64_t recordSize =
                    static_cast<int64_t>(
                        recordLayout.getSize().getQuantity()
                    );

                const int64_t tailPadding = recordSize - previousEnd;

                if (tailPadding < 0) {
                    paddingSupported = false;
                } else {
                    if (tailPadding > 0) {
                        llvm::json::Object region;
                        region["kind"] = "tail";
                        region["offset_bytes"] = previousEnd;
                        region["size_bytes"] = tailPadding;
                        paddingRegions.push_back(std::move(region));
                    }

                    item["padding_analysis_status"] = "available";
                    item["internal_padding_bytes"] = internalPadding;
                    item["tail_padding_bytes"] = tailPadding;
                    item["total_padding_bytes"] =
                        internalPadding + tailPadding;
                    item["padding_regions"] =
                        std::move(paddingRegions);
                }
            }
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

        // Compiler-derived declared type size and alignment.
        // These values follow the active Clang target and ABI.
        if (!type->isIncompleteType() &&
            !type->isDependentType() &&
            !type->isVariablyModifiedType()) {
            const auto typeInfo = context.getTypeInfoInChars(type);

            item["type_size_bytes"] = static_cast<int64_t>(
                typeInfo.Width.getQuantity()
            );

            item["type_alignment_bytes"] = static_cast<int64_t>(
                typeInfo.Align.getQuantity()
            );

            item["type_layout_source"] = "clang_target_abi";
        }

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

    bool TraverseFunctionDecl(clang::FunctionDecl* declaration) {
        if (!declaration) {
            return clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseFunctionDecl(declaration);
        }

        const std::string previousFunction = currentFunctionName;
        const std::string previousFunctionKey = currentFunctionKey;
        const std::int64_t previousLoopDepth = currentLoopDepth;
        const clang::FunctionDecl* previousFunctionDecl = currentFunctionDecl;

        currentFunctionDecl = declaration;
        currentFunctionName = declaration->getQualifiedNameAsString();
        currentFunctionKey = sourceKey(declaration->getLocation());
        currentLoopDepth = 0;

        const bool result =
            clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseFunctionDecl(declaration);
        currentFunctionDecl = previousFunctionDecl;

        if (declaration->doesThisDeclarationHaveABody() &&
            !sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {

            const auto& metrics = currentComplexity();

            llvm::json::Object item;
            item["function"] = currentFunctionName;
            item["function_key"] = currentFunctionKey;
            item["location"] = sourceLocation(
                declaration->getLocation(), sourceManager
            );

            item["loop_count"] = metrics.loopCount;
            item["for_loop_count"] = metrics.forLoopCount;
            item["while_loop_count"] = metrics.whileLoopCount;
            item["do_while_loop_count"] = metrics.doWhileLoopCount;
            item["range_for_loop_count"] = metrics.rangeForLoopCount;
            item["maximum_loop_nesting_depth"] =
                metrics.maximumLoopNestingDepth;

            item["if_statement_count"] = metrics.ifStatementCount;
            item["switch_statement_count"] =
                metrics.switchStatementCount;
            item["conditional_operator_count"] =
                metrics.conditionalOperatorCount;
            item["case_label_count"] = metrics.caseLabelCount;
            item["default_label_count"] = metrics.defaultLabelCount;

            std::string loopPattern = "no_loop_pattern";

            if (metrics.maximumLoopNestingDepth == 1)
                loopPattern = "single_level_loop_pattern";
            else if (metrics.maximumLoopNestingDepth >= 2)
                loopPattern = "nested_loop_pattern";

            item["loop_pattern"] = loopPattern;

            item["evidence"] = "static_ast";
            item["runtime_confirmed"] = false;
            item["analysis_scope"] = "function_body_ast";

            item["complexity_limitation"] =
                "Loop nesting is a structural signal, not a proven "
                "Big-O complexity result. Input bounds, loop conditions, "
                "early exits, and runtime behavior are not established.";

            FunctionComplexity.push_back(std::move(item));
        }

        currentFunctionName = previousFunction;
        currentFunctionKey = previousFunctionKey;
        currentLoopDepth = previousLoopDepth;

        return result;
    }

    bool TraverseForStmt(clang::ForStmt* statement) {
        if (!statement)
            return clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseForStmt(statement);

        ++currentLoopDepth;
        const bool result =
            clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseForStmt(statement);
        --currentLoopDepth;
        return result;
    }

    bool TraverseWhileStmt(clang::WhileStmt* statement) {
        if (!statement)
            return clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseWhileStmt(statement);

        ++currentLoopDepth;
        const bool result =
            clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseWhileStmt(statement);
        --currentLoopDepth;
        return result;
    }

    bool TraverseDoStmt(clang::DoStmt* statement) {
        if (!statement)
            return clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseDoStmt(statement);

        ++currentLoopDepth;
        const bool result =
            clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseDoStmt(statement);
        --currentLoopDepth;
        return result;
    }

    bool TraverseCXXForRangeStmt(clang::CXXForRangeStmt* statement) {
        if (!statement)
            return clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseCXXForRangeStmt(statement);

        ++currentLoopDepth;
        const bool result =
            clang::RecursiveASTVisitor<MemoraVisitor>::
                TraverseCXXForRangeStmt(statement);
        --currentLoopDepth;
        return result;
    }

    bool VisitForStmt(clang::ForStmt*) {
        ++currentComplexity().forLoopCount;
        recordLoop();
        return true;
    }

    bool VisitWhileStmt(clang::WhileStmt*) {
        ++currentComplexity().whileLoopCount;
        recordLoop();
        return true;
    }

    bool VisitDoStmt(clang::DoStmt*) {
        ++currentComplexity().doWhileLoopCount;
        recordLoop();
        return true;
    }

    bool VisitCXXForRangeStmt(clang::CXXForRangeStmt*) {
        ++currentComplexity().rangeForLoopCount;
        recordLoop();
        return true;
    }

    bool VisitIfStmt(clang::IfStmt*) {
        ++currentComplexity().ifStatementCount;
        return true;
    }

    bool VisitSwitchStmt(clang::SwitchStmt*) {
        ++currentComplexity().switchStatementCount;
        return true;
    }

    bool VisitConditionalOperator(clang::ConditionalOperator*) {
        ++currentComplexity().conditionalOperatorCount;
        return true;
    }

    bool VisitCaseStmt(clang::CaseStmt*) {
        ++currentComplexity().caseLabelCount;
        return true;
    }

    bool VisitDefaultStmt(clang::DefaultStmt*) {
        ++currentComplexity().defaultLabelCount;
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

    bool VisitParmVarDecl(clang::ParmVarDecl* declaration) {
        if (!declaration || declaration->isImplicit())
            return true;

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(declaration->getLocation()))) {
            return true;
        }

        clang::QualType type = declaration->getType();
        if (!type->isPointerType() && !type->isReferenceType())
            return true;

        const auto location = declaration->getLocation();
        const std::string key = sourceKey(location) + ":parameter";

        if (!SeenPointerEvents.insert(key).second)
            return true;

        llvm::json::Object event;
        event["kind"] = type->isPointerType()
            ? "pointer_parameter" : "reference_parameter";
        event["name"] = declaration->getNameAsString();
        event["type"] = type.getAsString();
        event["function"] = currentFunctionName;
        event["location"] = sourceLocation(location, sourceManager);
        event["evidence"] = "static_ast";
        event["runtime_confirmed"] = false;
        PointerEvents.push_back(std::move(event));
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

        if (type->isPointerType() || type->isReferenceType()) {
            const std::string key =
                sourceKey(declaration->getLocation()) + ":declaration";

            if (SeenPointerEvents.insert(key).second) {
                llvm::json::Object event;
                event["kind"] = type->isPointerType()
                    ? "pointer_declaration" : "reference_declaration";
                event["name"] = declaration->getNameAsString();
                event["qualified_name"] =
                    declaration->getQualifiedNameAsString();
                event["type"] = type.getAsString();
                event["function"] = currentFunctionName;
                event["is_global"] = declaration->hasGlobalStorage();
                event["location"] = sourceLocation(
                    declaration->getLocation(), sourceManager
                );
                event["evidence"] = "static_ast";
                event["runtime_confirmed"] = false;

                if (declaration->hasInit()) {
                    const clang::Expr* init =
                        declaration->getInit()->IgnoreParenImpCasts();
                    event["initializer_kind"] =
                        llvm::isa<clang::CXXNullPtrLiteralExpr>(init)
                            ? "null"
                            : "initialized_expression";
                } else {
                    event["initializer_kind"] = "uninitialized";
                }

                PointerEvents.push_back(std::move(event));
            }
        }

        if (declaration->hasInit()) {
            const clang::Expr* initializer =
                declaration->getInit()->IgnoreParenImpCasts();

            bool isAllocation = llvm::isa<clang::CXXNewExpr>(initializer);

            if (const auto* call =
                    llvm::dyn_cast<clang::CallExpr>(initializer)) {
                const clang::FunctionDecl* callee = call->getDirectCallee();

                if (callee) {
                    const std::string name = callee->getNameAsString();
                    isAllocation = name == "malloc" ||
                        name == "calloc" || name == "realloc";
                }
            }

            if (isAllocation) {
                AllocationOwnerByLocation[sourceKey(
                    initializer->getExprLoc()
                )] = declaration->getNameAsString();
            }
        }

        item["is_global"] = declaration->hasGlobalStorage();
        item["location"] = sourceLocation(
            declaration->getLocation(), sourceManager
        );

        Variables.push_back(std::move(item));
        return true;
    }

    bool VisitCXXNewExpr(clang::CXXNewExpr* expression) {
        addAllocationEvent(
            expression,
            expression->isArray() ? "new_array" : "new",
            "cxx",
            expression->getAllocatedType().getAsString()
        );
        return true;
    }

    bool VisitCXXDeleteExpr(clang::CXXDeleteExpr* expression) {
        std::string releasedVariable;

        const clang::Expr* argument =
            expression->getArgument()->IgnoreParenImpCasts();

        while (const auto* cast =
                   llvm::dyn_cast<clang::CastExpr>(argument)) {
            argument = cast->getSubExpr()->IgnoreParenImpCasts();
        }

        if (const auto* reference =
                llvm::dyn_cast<clang::DeclRefExpr>(argument)) {
            releasedVariable = reference->getDecl()->getNameAsString();
        }

        addAllocationEvent(
            expression,
            expression->isArrayForm() ? "delete_array" : "delete",
            "cxx",
            "",
            releasedVariable
        );
        return true;
    }

    bool VisitBinaryOperator(clang::BinaryOperator* expression) {
        if (!expression)
            return true;

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(expression->getExprLoc()))) {
            return true;
        }

        const clang::Expr* lhsExpr =
            expression->getLHS()->IgnoreParenImpCasts();
        const clang::Expr* rhs =
            expression->getRHS()->IgnoreParenImpCasts();

        // Pointer null comparisons.
        if (expression->isComparisonOp() &&
            (lhsExpr->getType()->isPointerType() ||
             rhs->getType()->isPointerType())) {
            const bool nullComparison =
                llvm::isa<clang::CXXNullPtrLiteralExpr>(lhsExpr) ||
                llvm::isa<clang::CXXNullPtrLiteralExpr>(rhs) ||
                (llvm::isa<clang::IntegerLiteral>(lhsExpr) &&
                 llvm::cast<clang::IntegerLiteral>(lhsExpr)->getValue() == 0) ||
                (llvm::isa<clang::IntegerLiteral>(rhs) &&
                 llvm::cast<clang::IntegerLiteral>(rhs)->getValue() == 0);

            if (nullComparison) {
                const std::string key =
                    sourceKey(expression->getExprLoc()) + ":null_check";

                if (SeenPointerEvents.insert(key).second) {
                    llvm::json::Object event;
                    event["kind"] = "null_check";
                    event["function"] = currentFunctionName;
                    event["location"] = sourceLocation(
                        expression->getExprLoc(), sourceManager
                    );
                    event["evidence"] = "static_ast";
                    event["runtime_confirmed"] = false;
                    PointerEvents.push_back(std::move(event));
                }
            }
        }

        // Pointer arithmetic.
        if ((expression->getOpcode() == clang::BO_Add ||
             expression->getOpcode() == clang::BO_Sub) &&
            (lhsExpr->getType()->isPointerType() ||
             rhs->getType()->isPointerType())) {
            const std::string key =
                sourceKey(expression->getExprLoc()) + ":pointer_arithmetic";

            if (SeenPointerEvents.insert(key).second) {
                llvm::json::Object event;
                event["kind"] = "pointer_arithmetic";
                event["function"] = currentFunctionName;
                event["location"] = sourceLocation(
                    expression->getExprLoc(), sourceManager
                );
                event["evidence"] = "static_ast";
                event["runtime_confirmed"] = false;
                PointerEvents.push_back(std::move(event));
            }
        }

        if (!expression->isAssignmentOp())
            return true;

        const auto* lhs =
            llvm::dyn_cast<clang::DeclRefExpr>(lhsExpr);

        if (!lhs)
            return true;

        const clang::ValueDecl* lhsDecl = lhs->getDecl();
        const clang::QualType lhsType = lhsDecl->getType();

        bool isAllocation = llvm::isa<clang::CXXNewExpr>(rhs);

        if (const auto* call = llvm::dyn_cast<clang::CallExpr>(rhs)) {
            const clang::FunctionDecl* callee = call->getDirectCallee();
            if (callee) {
                const std::string name = callee->getNameAsString();
                isAllocation = name == "malloc" ||
                    name == "calloc" || name == "realloc";
            }
        }

        if (isAllocation) {
            AllocationOwnerByLocation[sourceKey(rhs->getExprLoc())] =
                lhsDecl->getNameAsString();
        }

        if (lhsType->isPointerType() || lhsType->isReferenceType()) {
            const std::string key =
                sourceKey(expression->getExprLoc()) + ":assignment";

            if (SeenPointerEvents.insert(key).second) {
                llvm::json::Object event;
                event["kind"] = "pointer_assignment";
                event["target"] = lhsDecl->getNameAsString();
                event["function"] = currentFunctionName;
                event["target_type"] = lhsType.getAsString();
                event["location"] = sourceLocation(
                    expression->getExprLoc(), sourceManager
                );
                event["evidence"] = "static_ast";
                event["runtime_confirmed"] = false;
                PointerEvents.push_back(std::move(event));
            }

            const clang::ValueDecl* sourceDecl =
                getReferencedPointerDecl(rhs);

            if (sourceDecl) {
                llvm::json::Object relationship;
                relationship["source"] = lhsDecl->getNameAsString();
                relationship["target"] = sourceDecl->getNameAsString();
                relationship["function"] = currentFunctionName;
                relationship["relationship"] = "possible_alias";
                relationship["location"] = sourceLocation(
                    expression->getExprLoc(), sourceManager
                );
                relationship["evidence"] = "static_ast";
                relationship["runtime_confirmed"] = false;

                const std::string relationshipKey =
                    sourceKey(expression->getExprLoc()) + ":alias";

                if (SeenPointerRelationships.insert(
                        relationshipKey).second) {
                    PointerRelationships.push_back(
                        std::move(relationship)
                    );
                }
            }
        }

        return true;
    }

    bool VisitUnaryOperator(clang::UnaryOperator* expression) {
        if (!expression)
            return true;

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(expression->getExprLoc()))) {
            return true;
        }

        const auto opcode = expression->getOpcode();
        const bool relevant =
            opcode == clang::UO_Deref ||
            opcode == clang::UO_AddrOf ||
            opcode == clang::UO_PreInc ||
            opcode == clang::UO_PostInc ||
            opcode == clang::UO_PreDec ||
            opcode == clang::UO_PostDec;

        if (!relevant)
            return true;

        std::string kind;
        switch (opcode) {
            case clang::UO_Deref: kind = "dereference"; break;
            case clang::UO_AddrOf: kind = "address_of"; break;
            case clang::UO_PreInc:
            case clang::UO_PostInc:
            case clang::UO_PreDec:
            case clang::UO_PostDec:
                kind = "pointer_increment_decrement";
                break;
            default: return true;
        }

        const std::string key =
            sourceKey(expression->getExprLoc()) + ":" + kind;

        if (SeenPointerEvents.insert(key).second) {
            llvm::json::Object event;
            event["kind"] = kind;
            event["function"] = currentFunctionName;
            event["location"] = sourceLocation(
                expression->getExprLoc(), sourceManager
            );
            event["evidence"] = "static_ast";
            event["runtime_confirmed"] = false;

            if (const auto* reference =
                    llvm::dyn_cast<clang::DeclRefExpr>(
                        expression->getSubExpr()->IgnoreParenImpCasts())) {
                event["variable"] =
                    reference->getDecl()->getNameAsString();
            }

            PointerEvents.push_back(std::move(event));
        }

        if (opcode == clang::UO_Deref) {
            const clang::ValueDecl* variable =
                getReferencedPointerDecl(expression->getSubExpr());

            if (variable) {
                llvm::json::Object warning;
                warning["kind"] = "possible_null_dereference";
                warning["variable"] = variable->getNameAsString();
                warning["function"] = currentFunctionName;
                warning["location"] = sourceLocation(
                    expression->getExprLoc(), sourceManager
                );
                warning["confidence"] = "low";
                warning["explanation"] =
                    "A pointer is dereferenced. This structural analysis "
                    "does not prove that the pointer is null.";
                warning["recommendation"] =
                    "Validate the pointer's value and lifetime before use.";
                warning["evidence"] = "static_ast";
                warning["runtime_confirmed"] = false;
                warning["limitation"] =
                    "Path-sensitive null-state analysis is not performed.";

                const std::string warningKey =
                    sourceKey(expression->getExprLoc()) + ":null_deref";

                if (SeenPointerWarnings.insert(warningKey).second)
                    PointerWarnings.push_back(std::move(warning));
            }
        }

        return true;
    }

    bool VisitReturnStmt(clang::ReturnStmt* statement) {
        if (!statement || !statement->getRetValue())
            return true;

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(statement->getReturnLoc()))) {
            return true;
        }

        const clang::Expr* value =
            statement->getRetValue()->IgnoreParenImpCasts();

        const clang::ValueDecl* referenced =
            getReferencedPointerDecl(value);

        const bool returnsAddress =
            llvm::isa<clang::UnaryOperator>(value) &&
            llvm::cast<clang::UnaryOperator>(value)->getOpcode() ==
                clang::UO_AddrOf;

        if (referenced && currentFunctionDecl) {
            const auto* variable =
                llvm::dyn_cast<clang::VarDecl>(referenced);
            const clang::QualType returnType =
                currentFunctionDecl->getReturnType();
            const bool returnsLocalStorage =
                returnType->isReferenceType() ||
                (returnType->isPointerType() && returnsAddress);

            if (returnsLocalStorage && variable &&
                variable->hasLocalStorage() &&
                !llvm::isa<clang::ParmVarDecl>(variable)) {
                llvm::json::Object warning;
                warning["kind"] = "returns_address_of_local";
                warning["variable"] = variable->getNameAsString();
                warning["function"] = currentFunctionName;
                warning["location"] = sourceLocation(
                    statement->getReturnLoc(), sourceManager
                );
                warning["confidence"] = "high";
                warning["explanation"] =
                    "The return expression refers to a local variable "
                    "whose lifetime ends when the function returns.";
                warning["recommendation"] =
                    "Return an owning value, use suitable static storage, "
                    "or return a pointer/reference with a valid lifetime.";
                warning["evidence"] = "static_ast";
                warning["runtime_confirmed"] = false;
                warning["limitation"] =
                    "The analysis does not model custom lifetime extensions "
                    "or external ownership protocols.";

                const std::string key =
                    sourceKey(statement->getReturnLoc()) + ":local_return";

                if (SeenPointerWarnings.insert(key).second)
                    PointerWarnings.push_back(std::move(warning));
            }
        }

        if (referenced && currentFunctionDecl) {
            const clang::QualType returnType =
                currentFunctionDecl->getReturnType();

            if (returnType->isPointerType() ||
                returnType->isReferenceType()) {
                llvm::json::Object relationship;
                relationship["source"] = currentFunctionName;
                relationship["target"] =
                    referenced->getQualifiedNameAsString();
                relationship["relationship"] =
                    returnType->isPointerType()
                        ? "returns_pointer_to"
                        : "returns_reference_to";
                relationship["location"] = sourceLocation(
                    statement->getReturnLoc(), sourceManager
                );
                relationship["evidence"] = "static_ast";
                relationship["runtime_confirmed"] = false;
                relationship["limitation"] =
                    "The return relationship identifies the referenced "
                    "declaration, but does not prove the pointee's runtime "
                    "lifetime or ownership.";

                const std::string relationshipKey =
                    sourceKey(statement->getReturnLoc()) +
                    ":return_relationship";

                if (SeenPointerRelationships.insert(
                        relationshipKey).second) {
                    PointerRelationships.push_back(
                        std::move(relationship)
                    );
                }
            }
        }

        if (returnsAddress) {
            const std::string key =
                sourceKey(statement->getReturnLoc()) + ":address_return";

            if (SeenPointerEvents.insert(key).second) {
                llvm::json::Object event;
                event["kind"] = "return_address_expression";
                event["function"] = currentFunctionName;
                event["location"] = sourceLocation(
                    statement->getReturnLoc(), sourceManager
                );
                event["evidence"] = "static_ast";
                event["runtime_confirmed"] = false;
                PointerEvents.push_back(std::move(event));
            }
        }

        return true;
    }

    bool VisitCallExpr(clang::CallExpr* expression) {
        if (!expression)
            return true;

        if (sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(expression->getExprLoc()))) {
            return true;
        }

        // Record statically resolvable caller-to-callee relationships.
        if (const auto* directCallee = expression->getDirectCallee()) {
            if (!currentFunctionName.empty()) {
                llvm::json::Object callEdge;

                callEdge["caller"] = currentFunctionName;
                callEdge["callee"] =
                    directCallee->getQualifiedNameAsString();

                const auto& sourceManager = context.getSourceManager();
                auto presumedLocation =
                    sourceManager.getPresumedLoc(expression->getExprLoc());

                if (presumedLocation.isValid()) {
                    callEdge["file"] =
                        std::string(presumedLocation.getFilename());
                    callEdge["line"] =
                        static_cast<std::int64_t>(presumedLocation.getLine());
                    callEdge["column"] =
                        static_cast<std::int64_t>(presumedLocation.getColumn());
                }

                callEdge["evidence"] = "static_ast";
                callEdge["runtime_confirmed"] = false;

                FunctionCallEdges.push_back(std::move(callEdge));
            }
        }


        const clang::FunctionDecl* callee = expression->getDirectCallee();
        if (!callee)
            return true;

        // Map pointer/reference arguments to the corresponding callee
        // parameters. This is a static call-site relationship, not proof
        // of ownership transfer or runtime mutation.
        for (unsigned i = 0;
             i < expression->getNumArgs() &&
             i < callee->getNumParams(); ++i) {
            const clang::ParmVarDecl* parameter = callee->getParamDecl(i);
            const clang::QualType parameterType = parameter->getType();

            if (!parameterType->isPointerType() &&
                !parameterType->isReferenceType())
                continue;

            const clang::Expr* argument =
                expression->getArg(i)->IgnoreParenImpCasts();

            const clang::ValueDecl* argumentDecl =
                getReferencedPointerDecl(argument);

            llvm::json::Object flow;
            flow["caller"] = currentFunctionName;
            flow["callee"] = callee->getQualifiedNameAsString();
            flow["argument_index"] = static_cast<std::int64_t>(i);
            flow["parameter"] = parameter->getNameAsString();
            flow["parameter_type"] = parameterType.getAsString();
            flow["argument_type"] =
                argument->getType().getAsString();
            flow["passing_mode"] = parameterType->isPointerType()
                ? "pointer" : "reference";
            flow["possible_caller_memory_modification"] =
                parameterType->isReferenceType()
                    ? !parameterType.getNonReferenceType().isConstQualified()
                    : !parameterType->getPointeeType().isConstQualified();

            if (argumentDecl)
                flow["argument_variable"] =
                    argumentDecl->getNameAsString();

            flow["location"] = sourceLocation(
                expression->getExprLoc(), sourceManager
            );
            flow["evidence"] = "static_ast";
            flow["runtime_confirmed"] = false;
            flow["ownership_transfer"] = "unknown";
            flow["limitation"] =
                "Passing a pointer or reference does not establish "
                "whether the callee stores, frees, mutates, or takes "
                "ownership of the referenced object.";

            const std::string flowKey =
                sourceKey(expression->getExprLoc()) + ":" +
                std::to_string(i) + ":call_flow";

            if (SeenPointerCallFlows.insert(flowKey).second)
                PointerCallFlows.push_back(std::move(flow));

            if (argumentDecl) {
                llvm::json::Object relationship;
                relationship["source"] =
                    currentFunctionName + "::" +
                    argumentDecl->getNameAsString();
                relationship["target"] =
                    callee->getQualifiedNameAsString() + "::" +
                    parameter->getNameAsString();
                relationship["relationship"] = "argument_to_parameter";
                relationship["location"] = sourceLocation(
                    expression->getExprLoc(), sourceManager
                );
                relationship["evidence"] = "static_ast";
                relationship["runtime_confirmed"] = false;

                const std::string relationshipKey =
                    sourceKey(expression->getExprLoc()) + ":" +
                    std::to_string(i) + ":call_relationship";

                if (SeenPointerRelationships.insert(
                        relationshipKey).second) {
                    PointerRelationships.push_back(
                        std::move(relationship)
                    );
                }
            }
        }

        const std::string name = callee->getNameAsString();

        if (name == "malloc" || name == "calloc" ||
            name == "realloc" || name == "free") {
            std::string releasedVariable;

            if (name == "free" && expression->getNumArgs() > 0) {
                const clang::Expr* argument =
                    expression->getArg(0)->IgnoreParenImpCasts();

                while (const auto* cast =
                           llvm::dyn_cast<clang::CastExpr>(argument)) {
                    argument = cast->getSubExpr()->IgnoreParenImpCasts();
                }

                if (const auto* reference =
                        llvm::dyn_cast<clang::DeclRefExpr>(argument)) {
                    releasedVariable =
                        reference->getDecl()->getNameAsString();
                }
            }

            addAllocationEvent(
                expression,
                name,
                "c_heap",
                "",
                releasedVariable
            );
        }

        return true;
    }

private:
    const clang::FunctionDecl* currentFunctionDecl = nullptr;

    const clang::ValueDecl* getReferencedPointerDecl(
        const clang::Expr* expression) const {

        if (!expression)
            return nullptr;

        expression = expression->IgnoreParenImpCasts();

        while (const auto* unary =
                   llvm::dyn_cast<clang::UnaryOperator>(expression)) {
            if (unary->getOpcode() != clang::UO_AddrOf &&
                unary->getOpcode() != clang::UO_Deref)
                break;
            expression = unary->getSubExpr()->IgnoreParenImpCasts();
        }

        if (const auto* reference =
                llvm::dyn_cast<clang::DeclRefExpr>(expression))
            return llvm::dyn_cast<clang::ValueDecl>(
                reference->getDecl()
            );

        if (const auto* member =
                llvm::dyn_cast<clang::MemberExpr>(expression))
            return llvm::dyn_cast<clang::ValueDecl>(
                member->getMemberDecl()
            );

        return nullptr;
    }

    void addAllocationEvent(
        const clang::Expr* expression,
        const std::string& operation,
        const std::string& family,
        const std::string& allocatedType,
        const std::string& releasedVariable = "") {

        if (!expression)
            return;

        const clang::SourceLocation location =
            expression->getExprLoc();

        if (location.isInvalid() ||
            sourceManager.isInSystemHeader(
                sourceManager.getExpansionLoc(location))) {
            return;
        }

        if (!SeenAllocationEvents.insert(sourceKey(location)).second)
            return;

        llvm::json::Object event;
        event["operation"] = operation;
        event["family"] = family;
        event["allocated_type"] = allocatedType;
        event["function"] = currentFunctionName;
        event["location"] = sourceLocation(location, sourceManager);
        event["evidence"] = "static_ast";

        const auto owner = AllocationOwnerByLocation.find(
            sourceKey(location)
        );

        if (owner != AllocationOwnerByLocation.end())
            event["owner_variable"] = owner->second;

        if (!releasedVariable.empty())
            event["released_variable"] = releasedVariable;

        const auto sourceText = clang::Lexer::getSourceText(
            clang::CharSourceRange::getTokenRange(
                expression->getSourceRange()
            ),
            sourceManager,
            context.getLangOpts()
        );

        if (!sourceText.empty())
            event["expression"] = sourceText.str();

        AllocationEvents.push_back(std::move(event));
    }

    struct FunctionComplexityMetrics {
        std::int64_t loopCount = 0;
        std::int64_t forLoopCount = 0;
        std::int64_t whileLoopCount = 0;
        std::int64_t doWhileLoopCount = 0;
        std::int64_t rangeForLoopCount = 0;
        std::int64_t ifStatementCount = 0;
        std::int64_t switchStatementCount = 0;
        std::int64_t conditionalOperatorCount = 0;
        std::int64_t caseLabelCount = 0;
        std::int64_t defaultLabelCount = 0;
        std::int64_t maximumLoopNestingDepth = 0;
    };

    std::map<std::string, FunctionComplexityMetrics>
        functionComplexityMetrics;

    std::string currentFunctionName;
    std::string currentFunctionKey;
    std::int64_t currentLoopDepth = 0;

    FunctionComplexityMetrics& currentComplexity() {
        return functionComplexityMetrics[currentFunctionKey];
    }

    void recordLoop() {
        auto& metrics = currentComplexity();
        ++metrics.loopCount;

        metrics.maximumLoopNestingDepth = std::max(
            metrics.maximumLoopNestingDepth,
            currentLoopDepth
        );
    }
    std::unordered_map<std::string, std::string>
        AllocationOwnerByLocation;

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



llvm::json::Array analyzeAllocationLifetimes() {
    struct ActiveAllocation {
        std::string operation;
        std::string family;
        const llvm::json::Object* event;
    };

    llvm::json::Array warnings;
    std::unordered_map<std::string, ActiveAllocation> active;
    std::unordered_map<std::string, const llvm::json::Object*>
        previouslyReleased;

    auto copyLocation = [](
        llvm::json::Object& destination,
        const llvm::json::Object& event,
        const std::string& field) {

        const auto* location = event.getObject("location");
        if (!location)
            return;

        llvm::json::Object copied;

        if (auto file = location->getString("file"))
            copied["file"] = file->str();

        if (auto line = location->getInteger("line"))
            copied["line"] = *line;

        if (auto column = location->getInteger("column"))
            copied["column"] = *column;

        destination[field] = std::move(copied);
    };

    auto addWarning = [&](
        const std::string& kind,
        const std::string& message,
        const llvm::json::Object& event,
        const std::string& variable,
        const std::string& relatedOperation,
        const llvm::json::Object* relatedEvent = nullptr) {

        llvm::json::Object warning;

        warning["kind"] = kind;
        warning["severity"] = "warning";
        warning["message"] = message;
        warning["variable"] = variable;
        warning["evidence"] = "static_ast";
        warning["runtime_confirmed"] = false;

        if (kind == "potential_unreleased_allocation") {
            warning["confidence"] = "low";
            warning["explanation"] =
                "An allocation was observed, but no matching release was found in the analyzed function. The pointer may be released through another function, alias, or control-flow path.";
            warning["recommendation"] =
                "Trace all ownership paths and ensure the allocation is released on every applicable execution path. Consider RAII containers or smart pointers in C++.";
            warning["analysis_limitation"] =
                "This finding does not track aliases, interprocedural ownership, or all control-flow paths.";
        } else if (kind == "allocator_mismatch") {
            warning["confidence"] = "high";
            warning["explanation"] =
                "The observed allocation and release forms do not match. C++ new must pair with delete, new[] with delete[], and C heap allocation with free.";
            warning["recommendation"] =
                "Use the matching release operation: new/delete, new[]/delete[], or malloc-family/free.";
            warning["analysis_limitation"] =
                "The finding is based on statically observed operations and does not prove that this path executes at runtime.";
        } else if (kind == "pointer_reassigned_before_release") {
            warning["confidence"] = "medium";
            warning["explanation"] =
                "The pointer receives another allocation while an earlier allocation associated with that variable is still tracked.";
            warning["recommendation"] =
                "Release or transfer ownership of the previous allocation before overwriting the pointer. Consider using an owning smart pointer or container.";
            warning["analysis_limitation"] =
                "Pointer aliases, ownership transfers, and branch-sensitive control flow are not fully modeled.";
        } else if (kind == "double_release") {
            warning["confidence"] = "medium";
            warning["explanation"] =
                "A release operation was observed after an earlier release of the same tracked variable, with no intervening allocation detected.";
            warning["recommendation"] =
                "Ensure each allocation is released only once. Reset or transfer the pointer after release and review all ownership paths.";
            warning["analysis_limitation"] =
                "Alias analysis and path-sensitive execution analysis are not performed.";
        }

        if (auto function = event.getString("function"))
            warning["function"] = function->str();

        copyLocation(warning, event, "location");

        if (!relatedOperation.empty())
            warning["related_operation"] = relatedOperation;

        if (relatedEvent)
            copyLocation(warning, *relatedEvent, "related_location");

        warnings.push_back(std::move(warning));
    };

    for (const auto& value : AllocationEvents) {
        const auto* event = value.getAsObject();
        if (!event)
            continue;

        auto operationValue = event->getString("operation");
        auto familyValue = event->getString("family");
        auto functionValue = event->getString("function");
        const auto* location = event->getObject("location");

        if (!operationValue || !familyValue ||
            !functionValue || !location)
            continue;

        auto fileValue = location->getString("file");
        if (!fileValue)
            continue;

        const std::string operation = operationValue->str();
        const std::string family = familyValue->str();
        const std::string function = functionValue->str();
        const std::string file = fileValue->str();

        auto ownerValue = event->getString("owner_variable");
        auto releasedValue = event->getString("released_variable");

        const std::string variable =
            ownerValue ? ownerValue->str() : "";

        const std::string key =
            file + "|" + function + "|" + variable;

        // realloc updates the tracked allocation for its destination.
        if (operation == "realloc" && ownerValue) {
            active[key] = {"realloc", family, event};
            previouslyReleased.erase(key);
            continue;
        }

        const bool isAllocation =
            operation == "new" ||
            operation == "new_array" ||
            operation == "malloc" ||
            operation == "calloc";

        if (isAllocation && ownerValue) {
            previouslyReleased.erase(key);

            auto previous = active.find(key);

            if (previous != active.end()) {
                addWarning(
                    "pointer_reassigned_before_release",
                    "Pointer is assigned a new allocation before its previous allocation is released.",
                    *event,
                    variable,
                    previous->second.operation,
                    previous->second.event
                );
            }

            active[key] = {operation, family, event};
            continue;
        }

        const bool isRelease =
            operation == "delete" ||
            operation == "delete_array" ||
            operation == "free";

        if (!isRelease || !releasedValue)
            continue;

        const std::string releasedVariable = releasedValue->str();
        const std::string releaseKey =
            file + "|" + function + "|" + releasedVariable;

        auto allocation = active.find(releaseKey);

        if (allocation == active.end()) {
            auto previousRelease = previouslyReleased.find(releaseKey);

            if (previousRelease != previouslyReleased.end()) {
                addWarning(
                    "double_release",
                    "Pointer appears to be released more than once without a new allocation.",
                    *event,
                    releasedVariable,
                    operation,
                    previousRelease->second
                );
            }

            continue;
        }

        const std::string allocatedBy = allocation->second.operation;
        const llvm::json::Object* allocationEvent =
            allocation->second.event;

        const bool compatible =
            (allocatedBy == "new" && operation == "delete") ||
            (allocatedBy == "new_array" &&
                operation == "delete_array") ||
            ((allocatedBy == "malloc" ||
              allocatedBy == "calloc" ||
              allocatedBy == "realloc") &&
                operation == "free");

        if (!compatible) {
            addWarning(
                "allocator_mismatch",
                "Allocation and release operations use incompatible allocator families or forms.",
                *event,
                releasedVariable,
                allocatedBy,
                allocationEvent
            );

            active.erase(allocation);
            previouslyReleased[releaseKey] = event;
            continue;
        }

        active.erase(allocation);
        previouslyReleased[releaseKey] = event;
    }

    for (const auto& entry : active) {
        const auto& allocation = entry.second;
        const auto* event = allocation.event;

        if (!event)
            continue;

        auto owner = event->getString("owner_variable");

        addWarning(
            "potential_unreleased_allocation",
            "Allocation has no matching release in the analyzed function. This is a potential leak, not proof of a runtime leak.",
            *event,
            owner ? owner->str() : "",
            allocation.operation
        );
    }

    return warnings;
}

int main(int argc, const char** argv) {

    std::string compdbDirectory;
    std::string projectDirectory;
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

        if (argument == "--project") {
            if (i + 1 >= argc || !projectDirectory.empty()) {
                std::cerr << "Error: --project requires a directory.\\n";
                return 1;
            }
            projectDirectory = argv[++i];
            continue;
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

    // Discover translation units throughout a complete project.
    if (!projectDirectory.empty()) {
        namespace fs = std::filesystem;
        std::error_code error;
        fs::path root = fs::absolute(projectDirectory, error);

        if (error || !fs::is_directory(root)) {
            std::cerr << "Error: invalid project directory: "
                      << projectDirectory << "\\n";
            return 1;
        }

        const std::set<std::string> extensions = {
            ".c", ".cc", ".cpp", ".cxx", ".C", ".m", ".mm"
        };
        const std::set<std::string> excluded = {
            ".git", ".venv", "venv", "build", "dist",
            "node_modules", "__pycache__", ".pytest_cache",
            "tests", "test", "testing"
        };

        std::set<std::string> discovered;

        fs::recursive_directory_iterator it(
            root, fs::directory_options::skip_permission_denied, error
        );
        fs::recursive_directory_iterator end;

        while (it != end) {
            if (it->is_directory(error)) {
                if (excluded.count(it->path().filename().string()))
                    it.disable_recursion_pending();
            } else if (it->is_regular_file(error) &&
                       extensions.count(it->path().extension().string())) {
                discovered.insert(fs::absolute(it->path()).string());
            }

            error.clear();
            it.increment(error);
            if (error) error.clear();
        }

        sourceFiles.assign(discovered.begin(), discovered.end());

        if (sourceFiles.empty()) {
            std::cerr << "Error: no C/C++ source files found.\\n";
            return 1;
        }

        llvm::errs() << "Memora discovered " << sourceFiles.size()
                     << " C/C++ source files.\\n";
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


    // Resolve project compilation entries against each command's Directory.
    if (!projectDirectory.empty() && !compdbDirectory.empty()) {
        namespace fs = std::filesystem;

        std::error_code pathError;
        fs::path root = fs::weakly_canonical(projectDirectory, pathError);
        if (pathError) {
            std::cerr << "Could not resolve project directory.\n";
            return 1;
        }

        std::set<std::string> configuredFiles;

        for (const auto& command : compilationDatabase->getAllCompileCommands()) {
            fs::path commandDirectory(command.Directory);

            if (commandDirectory.is_relative())
                commandDirectory = fs::path(compdbDirectory) / commandDirectory;

            fs::path commandFile(command.Filename);

            if (commandFile.is_relative())
                commandFile = commandDirectory / commandFile;

            pathError.clear();
            fs::path absoluteFile =
                fs::weakly_canonical(commandFile, pathError);

            if (pathError)
                continue;

            fs::path relative = absoluteFile.lexically_relative(root);

            if (relative.empty() || relative.is_absolute() ||
                *relative.begin() == "..") {
                continue;
            }

            bool isTestFile = false;

            for (const auto& component : relative) {
                const std::string directory = component.string();

                if (directory == "tests" || directory == "test" ||
                    directory == "testing") {
                    isTestFile = true;
                    break;
                }
            }

            if (!isTestFile)
                configuredFiles.insert(absoluteFile.string());
        }

        sourceFiles.assign(configuredFiles.begin(), configuredFiles.end());

        if (sourceFiles.empty()) {
            std::cerr
                << "Error: no project source files have compile commands in "
                << compdbDirectory << ".\n";
            return 1;
        }

        llvm::errs() << "Memora selected " << sourceFiles.size()
                     << " configured translation units from the compilation "
                        "database.\n";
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
    output["call_graph"] = llvm::json::Value(llvm::json::Array(FunctionCallEdges));


    // Build a normalized function call graph while preserving the
    // original call_graph output for backward compatibility.
    {
        struct CallNodeInfo {
            std::string name;
            std::string file;
            std::int64_t line = 0;
            std::int64_t incoming = 0;
            std::int64_t outgoing = 0;
        };

        std::unordered_map<std::string, CallNodeInfo> callNodes;
        std::unordered_map<std::string, std::int64_t> edgeCounts;
        llvm::json::Array callEdges;

        auto ensureCallNode = [&](const std::string& name) -> CallNodeInfo& {
            auto result = callNodes.emplace(name, CallNodeInfo{});
            CallNodeInfo& node = result.first->second;
            node.name = name;
            return node;
        };

        for (const auto& rawEdge : FunctionCallEdges) {
            const auto* edge = rawEdge.getAsObject();
            if (!edge)
                continue;

            auto caller = edge->getString("caller");
            auto callee = edge->getString("callee");

            if (!caller || !callee ||
                caller->empty() || callee->empty())
                continue;

            CallNodeInfo& callerNode = ensureCallNode(caller->str());
            CallNodeInfo& calleeNode = ensureCallNode(callee->str());

            ++callerNode.outgoing;
            ++calleeNode.incoming;

            const std::string edgeKey =
                caller->str() + "\n" + callee->str();
            ++edgeCounts[edgeKey];

            llvm::json::Object normalizedEdge;
            normalizedEdge["source"] = caller->str();
            normalizedEdge["target"] = callee->str();
            normalizedEdge["edge_type"] = "calls";
            normalizedEdge["evidence"] = "static_ast";
            normalizedEdge["runtime_confirmed"] = false;

            if (auto file = edge->getString("file"))
                normalizedEdge["file"] = file->str();
            if (auto line = edge->getInteger("line"))
                normalizedEdge["line"] = *line;
            if (auto column = edge->getInteger("column"))
                normalizedEdge["column"] = *column;

            callEdges.push_back(std::move(normalizedEdge));
        }


        // Detect recursive functions and mutually recursive SCCs.
        std::unordered_map<std::string, std::vector<std::string>> adjacency;
        std::unordered_set<std::string> directRecursiveFunctions;
        std::int64_t directRecursiveCallCount = 0;

        for (const auto& rawEdge : callEdges) {
            const auto* edge = rawEdge.getAsObject();
            if (!edge)
                continue;

            auto source = edge->getString("source");
            auto target = edge->getString("target");
            if (!source || !target)
                continue;

            adjacency[source->str()].push_back(target->str());

            if (source->str() == target->str()) {
                directRecursiveFunctions.insert(source->str());
                ++directRecursiveCallCount;
            }
        }

        std::unordered_map<std::string, int> discoveryIndex;
        std::unordered_map<std::string, int> lowLink;
        std::unordered_set<std::string> onStack;
        std::vector<std::string> tarjanStack;
        std::vector<std::vector<std::string>> recursionComponents;
        int nextDiscoveryIndex = 0;

        std::function<void(const std::string&)> strongConnect;
        strongConnect = [&](const std::string& functionName) {
            discoveryIndex[functionName] = nextDiscoveryIndex;
            lowLink[functionName] = nextDiscoveryIndex;
            ++nextDiscoveryIndex;

            tarjanStack.push_back(functionName);
            onStack.insert(functionName);

            for (const auto& callee : adjacency[functionName]) {
                if (discoveryIndex.find(callee) == discoveryIndex.end()) {
                    strongConnect(callee);
                    lowLink[functionName] = std::min(
                        lowLink[functionName], lowLink[callee]
                    );
                } else if (onStack.find(callee) != onStack.end()) {
                    lowLink[functionName] = std::min(
                        lowLink[functionName], discoveryIndex[callee]
                    );
                }
            }

            if (lowLink[functionName] != discoveryIndex[functionName])
                return;

            std::vector<std::string> component;
            while (!tarjanStack.empty()) {
                std::string member = tarjanStack.back();
                tarjanStack.pop_back();
                onStack.erase(member);
                component.push_back(member);

                if (member == functionName)
                    break;
            }

            bool isRecursive = component.size() > 1;
            if (!isRecursive && !component.empty()) {
                const auto& name = component.front();
                isRecursive =
                    directRecursiveFunctions.find(name) !=
                    directRecursiveFunctions.end();
            }

            if (isRecursive) {
                std::sort(component.begin(), component.end());
                recursionComponents.push_back(std::move(component));
            }
        };

        for (const auto& entry : callNodes) {
            if (discoveryIndex.find(entry.first) == discoveryIndex.end())
                strongConnect(entry.first);
        }

        std::unordered_map<std::string, std::int64_t> recursionComponentByFunction;
        std::unordered_set<std::string> recursiveFunctions;
        std::int64_t mutualRecursiveComponentCount = 0;

        llvm::json::Array recursionComponentArray;

        for (std::size_t i = 0; i < recursionComponents.size(); ++i) {
            const auto& component = recursionComponents[i];

            llvm::json::Object componentObject;
            componentObject["id"] = static_cast<std::int64_t>(i);
            componentObject["kind"] =
                component.size() > 1 ? "mutual_recursion" : "direct_recursion";

            llvm::json::Array members;
            for (const auto& member : component) {
                members.push_back(member);
                recursiveFunctions.insert(member);
                recursionComponentByFunction[member] =
                    static_cast<std::int64_t>(i);
            }

            componentObject["functions"] = std::move(members);
            componentObject["function_count"] =
                static_cast<std::int64_t>(component.size());

            if (component.size() > 1)
                ++mutualRecursiveComponentCount;

            recursionComponentArray.push_back(std::move(componentObject));
        }

        std::int64_t recursiveFunctionCount =
            static_cast<std::int64_t>(recursiveFunctions.size());

        llvm::json::Array callNodeArray;
        std::int64_t leafFunctions = 0;
        std::int64_t uncalledFunctions = 0;
        std::int64_t totalIncoming = 0;
        std::int64_t totalOutgoing = 0;

        for (auto& entry : callNodes) {
            const CallNodeInfo& info = entry.second;

            llvm::json::Object node;
            node["id"] = info.name;
            node["name"] = info.name;
            node["node_type"] = "function";
            node["incoming_call_count"] = info.incoming;
            node["outgoing_call_count"] = info.outgoing;
            node["is_recursive"] =
                recursiveFunctions.find(info.name) != recursiveFunctions.end();

            auto recursionComponent =
                recursionComponentByFunction.find(info.name);
            if (recursionComponent != recursionComponentByFunction.end())
                node["recursion_component"] = recursionComponent->second;

            node["evidence"] = "static_ast";
            node["runtime_confirmed"] = false;

            if (info.incoming == 0)
                ++uncalledFunctions;
            if (info.outgoing == 0)
                ++leafFunctions;

            totalIncoming += info.incoming;
            totalOutgoing += info.outgoing;

            callNodeArray.push_back(std::move(node));
        }

        // Every emitted edge must reference an emitted function node.
        std::unordered_map<std::string, bool> knownFunctions;
        for (const auto& entry : callNodes)
            knownFunctions[entry.first] = true;

        std::int64_t danglingCallEdges = 0;
        for (const auto& rawEdge : callEdges) {
            const auto* edge = rawEdge.getAsObject();
            if (!edge)
                continue;

            auto from = edge->getString("source");
            auto to = edge->getString("target");

            if (!from || !to ||
                knownFunctions.find(from->str()) == knownFunctions.end() ||
                knownFunctions.find(to->str()) == knownFunctions.end()) {
                ++danglingCallEdges;
            }
        }

        llvm::json::Object callGraph;
        callGraph["schema_version"] = "1.0";
        callGraph["evidence"] = "static_ast";
        callGraph["runtime_confirmed"] = false;
        callGraph["node_count"] =
            static_cast<std::int64_t>(callNodeArray.size());
        callGraph["edge_count"] =
            static_cast<std::int64_t>(callEdges.size());

        llvm::json::Object metrics;
        metrics["function_count"] =
            static_cast<std::int64_t>(callNodes.size());
        metrics["call_site_count"] =
            static_cast<std::int64_t>(callEdges.size());
        metrics["functions_with_no_incoming_calls"] = uncalledFunctions;
        metrics["functions_with_no_outgoing_calls"] = leafFunctions;
        metrics["total_incoming_calls"] = totalIncoming;
        metrics["total_outgoing_calls"] = totalOutgoing;
        metrics["unique_caller_callee_pairs"] =
            static_cast<std::int64_t>(edgeCounts.size());
        metrics["recursive_function_count"] = recursiveFunctionCount;
        metrics["recursive_component_count"] =
            static_cast<std::int64_t>(recursionComponents.size());
        metrics["direct_recursive_function_count"] =
            static_cast<std::int64_t>(directRecursiveFunctions.size());
        metrics["direct_recursive_call_count"] = directRecursiveCallCount;
        metrics["mutual_recursive_component_count"] =
            mutualRecursiveComponentCount;

        llvm::json::Object recursion;
        recursion["evidence"] = "static_ast";
        recursion["runtime_confirmed"] = false;
        recursion["algorithm"] = "tarjan_strongly_connected_components";
        recursion["recursive_function_count"] = recursiveFunctionCount;
        recursion["component_count"] =
            static_cast<std::int64_t>(recursionComponents.size());
        recursion["direct_recursive_call_count"] = directRecursiveCallCount;
        recursion["components"] = std::move(recursionComponentArray);

        callGraph["recursion"] = std::move(recursion);
        callGraph["metrics"] = std::move(metrics);

        llvm::json::Object integrity;
        integrity["validated"] = true;
        integrity["valid"] = danglingCallEdges == 0;
        integrity["dangling_edges"] = danglingCallEdges;
        callGraph["integrity"] = std::move(integrity);

        callGraph["nodes"] = std::move(callNodeArray);
        callGraph["edges"] = std::move(callEdges);

        output["function_call_graph"] = std::move(callGraph);
    }

    output["functions"] = std::move(Functions);
    output["function_complexity"] = std::move(FunctionComplexity);
    output["variables"] = std::move(Variables);
    auto memoryWarnings = analyzeAllocationLifetimes();

    std::unordered_map<std::string, std::int64_t> allocationCounts;
    std::unordered_map<std::string, std::int64_t> releaseCounts;
    std::unordered_map<std::string, std::int64_t> warningCounts;

    std::int64_t allocationCount = 0;
    std::int64_t releaseCount = 0;
    std::int64_t otherEventCount = 0;

    for (const auto& value : AllocationEvents) {
        const auto* event = value.getAsObject();
        if (!event)
            continue;

        auto operationValue = event->getString("operation");
        if (!operationValue)
            continue;

        const std::string operation = operationValue->str();

        if (operation == "new" || operation == "new_array" ||
            operation == "malloc" || operation == "calloc") {
            ++allocationCount;
            ++allocationCounts[operation];
        } else if (operation == "delete" ||
                   operation == "delete_array" ||
                   operation == "free") {
            ++releaseCount;
            ++releaseCounts[operation];
        } else {
            ++otherEventCount;
        }
    }

    for (const auto& value : memoryWarnings) {
        const auto* warning = value.getAsObject();
        if (!warning)
            continue;

        auto kind = warning->getString("kind");
        if (kind)
            ++warningCounts[kind->str()];
    }

    llvm::json::Object allocationOperations;
    for (const auto& entry : allocationCounts)
        allocationOperations[entry.first] = entry.second;

    llvm::json::Object releaseOperations;
    for (const auto& entry : releaseCounts)
        releaseOperations[entry.first] = entry.second;

    llvm::json::Object warningCategories;
    for (const auto& entry : warningCounts)
        warningCategories[entry.first] = entry.second;

    
struct FunctionMemoryStats {
    std::string file;
    std::string function;
    std::int64_t events = 0;
    std::int64_t allocations = 0;
    std::int64_t releases = 0;
    std::int64_t otherEvents = 0;
    std::int64_t warnings = 0;
    std::unordered_map<std::string, std::int64_t> warningKinds;
};

std::unordered_map<std::string, FunctionMemoryStats> functionStats;

auto getFunctionStats = [&](
    const std::string& file,
    const std::string& function) -> FunctionMemoryStats& {

    const std::string key = file + "|" + function;
    auto& stats = functionStats[key];
    stats.file = file;
    stats.function = function;
    return stats;
};

for (const auto& value : AllocationEvents) {
    const auto* event = value.getAsObject();
    if (!event)
        continue;

    auto function = event->getString("function");
    const auto* location = event->getObject("location");
    if (!function || !location)
        continue;

    auto file = location->getString("file");
    if (!file)
        continue;

    auto& stats = getFunctionStats(file->str(), function->str());
    ++stats.events;

    auto operation = event->getString("operation");
    if (!operation)
        continue;

    const std::string op = operation->str();

    if (op == "new" || op == "new_array" ||
        op == "malloc" || op == "calloc") {
        ++stats.allocations;
    } else if (op == "delete" ||
               op == "delete_array" ||
               op == "free") {
        ++stats.releases;
    } else {
        ++stats.otherEvents;
    }
}

for (const auto& value : memoryWarnings) {
    const auto* warning = value.getAsObject();
    if (!warning)
        continue;

    auto function = warning->getString("function");
    const auto* location = warning->getObject("location");
    if (!function || !location)
        continue;

    auto file = location->getString("file");
    if (!file)
        continue;

    auto& stats = getFunctionStats(file->str(), function->str());
    ++stats.warnings;

    auto kind = warning->getString("kind");
    if (kind)
        ++stats.warningKinds[kind->str()];
}

llvm::json::Array functionSummaries;

for (const auto& entry : functionStats) {
    const auto& stats = entry.second;

    llvm::json::Object functionSummary;
    functionSummary["file"] = stats.file;
    functionSummary["function"] = stats.function;
    functionSummary["event_count"] = stats.events;
    functionSummary["allocation_count"] = stats.allocations;
    functionSummary["release_count"] = stats.releases;
    functionSummary["other_event_count"] = stats.otherEvents;
    functionSummary["warning_count"] = stats.warnings;

    llvm::json::Object categories;
    for (const auto& category : stats.warningKinds)
        categories[category.first] = category.second;

    functionSummary["warning_categories"] = std::move(categories);

    functionSummaries.push_back(std::move(functionSummary));
}

// Consolidated per-function engineering profiles.
// Existing source arrays and graphs are read without moving or modifying them.
{
    struct EngineeringProfile {
        std::string file;
        std::string function;

        bool complexityAvailable = false;
        bool memoryAvailable = false;
        bool callGraphObserved = false;

        std::int64_t loopCount = 0;
        std::int64_t maximumLoopDepth = 0;
        std::int64_t ifCount = 0;
        std::int64_t switchCount = 0;
        std::int64_t conditionalCount = 0;

        std::int64_t allocationCount = 0;
        std::int64_t releaseCount = 0;
        std::int64_t memoryEventCount = 0;
        std::int64_t memoryWarningCount = 0;

        bool pointerWarningsAvailable = false;
        std::int64_t pointerWarningCount = 0;
        std::int64_t highConfidencePointerWarningCount = 0;
        std::int64_t lowConfidencePointerWarningCount = 0;

        std::int64_t incomingCalls = 0;
        std::int64_t outgoingCalls = 0;

        bool recursive = false;
        std::string recursionComponent;
    };

    std::map<std::string, EngineeringProfile> profiles;

    auto profileKey = [](const std::string& file,
                         const std::string& function) {
        return file + "|" + function;
    };

    auto getProfile = [&](const std::string& file,
                          const std::string& function)
        -> EngineeringProfile& {
        auto& profile = profiles[profileKey(file, function)];
        profile.file = file;
        profile.function = function;
        return profile;
    };

    auto readInteger = [](const llvm::json::Object* object,
                          llvm::StringRef key) -> std::int64_t {
        if (!object)
            return 0;
        auto value = object->getInteger(key);
        return value ? *value : 0;
    };

    // Establish the function inventory from Clang declarations.
    if (const auto* functions = output.getArray("functions")) {
        for (const auto& value : *functions) {
            const auto* function = value.getAsObject();
            if (!function)
                continue;

            auto name = function->getString("name");
            const auto* location = function->getObject("location");
            auto file = location
                ? location->getString("file")
                : std::optional<llvm::StringRef>();

            if (!name || !file)
                continue;

            getProfile(file->str(), name->str());
        }
    }

    // Merge loop and branch metrics using the source location identity.
    if (const auto* complexity = output.getArray("function_complexity")) {
        for (const auto& value : *complexity) {
            const auto* item = value.getAsObject();
            if (!item)
                continue;

            auto name = item->getString("function");
            const auto* location = item->getObject("location");
            auto file = location
                ? location->getString("file")
                : std::optional<llvm::StringRef>();

            if (!name || !file)
                continue;

            auto& profile = getProfile(file->str(), name->str());
            profile.complexityAvailable = true;
            profile.loopCount = readInteger(item, "loop_count");
            profile.maximumLoopDepth =
                readInteger(item, "maximum_loop_nesting_depth");
            profile.ifCount = readInteger(item, "if_statement_count");
            profile.switchCount =
                readInteger(item, "switch_statement_count");
            profile.conditionalCount =
                readInteger(item, "conditional_operator_count");
        }
    }

    // Merge function memory summaries using exact file + function keys.
    for (const auto& value : functionSummaries) {
        const auto* summary = value.getAsObject();
        if (!summary)
            continue;

        auto file = summary->getString("file");
        auto name = summary->getString("function");
        if (!file || !name)
            continue;

        auto& profile = getProfile(file->str(), name->str());
        profile.memoryAvailable = true;
        profile.allocationCount =
            readInteger(summary, "allocation_count");
        profile.releaseCount =
            readInteger(summary, "release_count");
        profile.memoryEventCount =
            readInteger(summary, "event_count");
        profile.memoryWarningCount =
            readInteger(summary, "warning_count");
    }

    // Merge pointer warnings by exact source file and function identity.
    // Confidence is retained: a high-confidence lifetime defect is treated
    // differently from a low-confidence structural dereference indicator.
    {
        // Profiles are built before pointer_warnings is moved into output.
        // Read the in-memory warning collection directly.
        const auto* pointerWarnings = &PointerWarnings;
        for (const auto& value : *pointerWarnings) {
            const auto* warning = value.getAsObject();
            if (!warning)
                continue;

            auto name = warning->getString("function");
            const auto* location = warning->getObject("location");
            auto file = location
                ? location->getString("file")
                : std::optional<llvm::StringRef>();

            if (!name || !file)
                continue;

            auto& profile = getProfile(file->str(), name->str());
            profile.pointerWarningsAvailable = true;
            ++profile.pointerWarningCount;

            auto confidence = warning->getString("confidence");
            if (confidence && confidence->equals("high")) {
                ++profile.highConfidencePointerWarningCount;
            } else if (confidence && confidence->equals("low")) {
                ++profile.lowConfidencePointerWarningCount;
            }
        }
    }

    // Call graph nodes are keyed by qualified function name. Their counts
    // aggregate observations across analyzed translation units.
    if (const auto* callGraph = output.getObject("function_call_graph")) {
        if (const auto* nodes = callGraph->getArray("nodes")) {
            for (const auto& value : *nodes) {
                const auto* node = value.getAsObject();
                if (!node)
                    continue;

                auto name = node->getString("name");
                if (!name)
                    continue;

                const std::string functionName = name->str();

                for (auto& entry : profiles) {
                    auto& profile = entry.second;
                    if (profile.function != functionName)
                        continue;

                    profile.callGraphObserved = true;
                    profile.incomingCalls =
                        readInteger(node, "incoming_call_count");
                    profile.outgoingCalls =
                        readInteger(node, "outgoing_call_count");

                    auto recursive = node->getBoolean("is_recursive");
                    profile.recursive = recursive && *recursive;

                    auto component =
                        node->getInteger("recursion_component");
                    if (component)
                        profile.recursionComponent =
                            std::to_string(*component);
                }
            }
        }
    }

    // Derive transparent structural risk indicators.
    llvm::json::Array profileArray;
    std::int64_t highRiskCount = 0;
    std::int64_t mediumRiskCount = 0;
    std::int64_t lowRiskCount = 0;

    for (const auto& entry : profiles) {
        const auto& profile = entry.second;

        llvm::json::Object item;
        item["file"] = profile.file;
        item["function"] = profile.function;

        llvm::json::Object execution;
        execution["available"] = profile.callGraphObserved;
        execution["incoming_call_count"] = profile.incomingCalls;
        execution["outgoing_call_count"] = profile.outgoingCalls;
        execution["is_recursive"] = profile.recursive;

        if (!profile.recursionComponent.empty())
            execution["recursion_component"] =
                profile.recursionComponent;

        execution["evidence"] = "static_ast";
        execution["runtime_confirmed"] = false;
        item["execution"] = std::move(execution);

        llvm::json::Object complexity;
        complexity["available"] = profile.complexityAvailable;
        complexity["loop_count"] = profile.loopCount;
        complexity["maximum_loop_nesting_depth"] =
            profile.maximumLoopDepth;
        complexity["if_statement_count"] = profile.ifCount;
        complexity["switch_statement_count"] = profile.switchCount;
        complexity["conditional_operator_count"] =
            profile.conditionalCount;
        complexity["evidence"] = "static_ast";
        complexity["runtime_confirmed"] = false;
        complexity["interpretation"] =
            "Structural metrics only; these values do not prove Big-O complexity.";
        item["complexity"] = std::move(complexity);

        llvm::json::Object memory;
        memory["available"] = profile.memoryAvailable;
        memory["allocation_count"] = profile.allocationCount;
        memory["release_count"] = profile.releaseCount;
        memory["event_count"] = profile.memoryEventCount;
        memory["warning_count"] = profile.memoryWarningCount;
        memory["evidence"] = "static_ast";
        memory["runtime_confirmed"] = false;
        item["memory"] = std::move(memory);

        llvm::json::Object pointerAnalysis;
        pointerAnalysis["available"] = profile.pointerWarningsAvailable;
        pointerAnalysis["warning_count"] = profile.pointerWarningCount;
        pointerAnalysis["high_confidence_warning_count"] =
            profile.highConfidencePointerWarningCount;
        pointerAnalysis["low_confidence_warning_count"] =
            profile.lowConfidencePointerWarningCount;
        pointerAnalysis["evidence"] = "static_ast";
        pointerAnalysis["runtime_confirmed"] = false;
        item["pointer_analysis"] = std::move(pointerAnalysis);

        llvm::json::Array riskFlags;

        if (profile.maximumLoopDepth >= 2)
            riskFlags.push_back("nested_loop_structure");

        if (profile.recursive)
            riskFlags.push_back("recursive_call_structure");

        if (profile.memoryWarningCount > 0)
            riskFlags.push_back("static_memory_warnings");

        if (profile.highConfidencePointerWarningCount > 0)
            riskFlags.push_back("high_confidence_pointer_lifetime_warning");

        if (profile.lowConfidencePointerWarningCount > 0)
            riskFlags.push_back("low_confidence_pointer_warning");

        if (profile.allocationCount > 0)
            riskFlags.push_back("observed_dynamic_allocations");

        std::string riskLevel = "low";
        if (profile.highConfidencePointerWarningCount > 0 ||
            (profile.memoryWarningCount > 0 &&
             (profile.maximumLoopDepth >= 2 || profile.recursive))) {
            riskLevel = "high";
            ++highRiskCount;
        } else if (profile.memoryWarningCount > 0 ||
                   profile.pointerWarningCount > 0 ||
                   profile.maximumLoopDepth >= 2 ||
                   profile.recursive) {
            riskLevel = "medium";
            ++mediumRiskCount;
        } else {
            ++lowRiskCount;
        }

        item["risk_level"] = riskLevel;
        item["risk_flags"] = std::move(riskFlags);
        item["risk_interpretation"] =
            "Heuristic prioritization based on static complexity, memory, "
            "call-graph, and pointer-warning indicators; a high-confidence "
            "pointer lifetime warning independently raises risk to high. "
            "This is not a probability or runtime measurement.";

        item["evidence"] = "static_ast";
        item["runtime_confirmed"] = false;

        llvm::json::Object availability;
        availability["execution"] = profile.callGraphObserved;
        availability["complexity"] = profile.complexityAvailable;
        availability["memory"] = profile.memoryAvailable;
        item["availability"] = std::move(availability);

        profileArray.push_back(std::move(item));
    }

    llvm::json::Object metrics;
    metrics["profile_count"] =
        static_cast<std::int64_t>(profileArray.size());
    metrics["high_risk_profile_count"] = highRiskCount;
    metrics["medium_risk_profile_count"] = mediumRiskCount;
    metrics["low_risk_profile_count"] = lowRiskCount;

    llvm::json::Object engineeringProfiles;
    engineeringProfiles["schema_version"] = "1.0";
    engineeringProfiles["evidence"] = "static_ast";
    engineeringProfiles["runtime_confirmed"] = false;
    engineeringProfiles["analysis_scope"] =
        "Merged Clang function declarations, AST complexity metrics, "
        "static call graph observations, function memory summaries, "
        "and confidence-aware pointer warnings.";
    engineeringProfiles["metrics"] = std::move(metrics);
    engineeringProfiles["profiles"] = std::move(profileArray);

    output["function_engineering_profiles"] =
        std::move(engineeringProfiles);
}

// Build a function-to-memory-behavior graph from the existing
// function summaries. Counts remain static AST observations.
{
    llvm::json::Array functionMemoryNodes;
    llvm::json::Array functionMemoryEdges;

    std::int64_t functionCount = 0;
    std::int64_t activityNodeCount = 0;
    std::int64_t allocationTotal = 0;
    std::int64_t releaseTotal = 0;
    std::int64_t warningTotal = 0;
    std::int64_t functionsWithWarnings = 0;
    std::int64_t functionsWithAllocations = 0;

    std::unordered_map<std::string, bool> functionNodeIds;
    std::unordered_map<std::string, bool> activityNodeIds;

    for (const auto& summaryValue : functionSummaries) {
        const auto* summary = summaryValue.getAsObject();
        if (!summary)
            continue;

        auto file = summary->getString("file");
        auto function = summary->getString("function");

        if (!file || !function)
            continue;

        const std::string functionId =
            "function_memory:" + file->str() + "|" + function->str();

        if (!functionNodeIds.emplace(functionId, true).second)
            continue;

        auto allocations = summary->getInteger("allocation_count");
        auto releases = summary->getInteger("release_count");
        auto otherEvents = summary->getInteger("other_event_count");
        auto warnings = summary->getInteger("warning_count");
        auto events = summary->getInteger("event_count");

        const std::int64_t allocationValue = allocations ? *allocations : 0;
        const std::int64_t releaseValue = releases ? *releases : 0;
        const std::int64_t otherValue = otherEvents ? *otherEvents : 0;
        const std::int64_t warningValue = warnings ? *warnings : 0;
        const std::int64_t eventValue = events ? *events : 0;

        allocationTotal += allocationValue;
        releaseTotal += releaseValue;
        warningTotal += warningValue;

        if (allocationValue > 0)
            ++functionsWithAllocations;
        if (warningValue > 0)
            ++functionsWithWarnings;

        llvm::json::Object functionNode;
        functionNode["id"] = functionId;
        functionNode["node_type"] = "function_memory";
        functionNode["label"] = function->str();
        functionNode["function"] = function->str();
        functionNode["file"] = file->str();
        functionNode["event_count"] = eventValue;
        functionNode["allocation_count"] = allocationValue;
        functionNode["release_count"] = releaseValue;
        functionNode["other_event_count"] = otherValue;
        functionNode["warning_count"] = warningValue;
        functionNode["evidence"] = "static_ast";
        functionNode["runtime_confirmed"] = false;

        functionMemoryNodes.push_back(std::move(functionNode));
        ++functionCount;

        auto addActivity = [&](
            const std::string& category,
            std::int64_t count) {

            if (count <= 0)
                return;

            const std::string activityId =
                functionId + ":activity:" + category;

            if (!activityNodeIds.emplace(activityId, true).second)
                return;

            llvm::json::Object activityNode;
            activityNode["id"] = activityId;
            activityNode["node_type"] = "memory_activity";
            activityNode["label"] = category;
            activityNode["activity_type"] = category;
            activityNode["function"] = function->str();
            activityNode["file"] = file->str();
            activityNode["count"] = count;
            activityNode["evidence"] = "static_ast";
            activityNode["runtime_confirmed"] = false;

            functionMemoryNodes.push_back(std::move(activityNode));
            ++activityNodeCount;

            llvm::json::Object edge;
            edge["id"] = functionId + "->" + activityId;
            edge["source"] = functionId;
            edge["target"] = activityId;
            edge["edge_type"] = "has_memory_activity";
            edge["activity_type"] = category;
            edge["count"] = count;
            edge["evidence"] = "static_ast";

            functionMemoryEdges.push_back(std::move(edge));
        };

        addActivity("allocation", allocationValue);
        addActivity("release", releaseValue);
        addActivity("other_event", otherValue);
        addActivity("warning", warningValue);

        // Preserve individual warning categories as distinct activities.
        if (const auto* categories =
                summary->getObject("warning_categories")) {
            for (const auto& category : *categories) {
                auto count = category.second.getAsInteger();
                if (!count || *count <= 0)
                    continue;

                addActivity(
                    "warning:" + category.first.str(),
                    *count
                );
            }
        }
    }

    // Validate every edge against the generated node IDs.
    std::unordered_map<std::string, bool> allNodeIds =
        functionNodeIds;

    for (const auto& entry : activityNodeIds)
        allNodeIds.emplace(entry.first, true);

    std::int64_t danglingEdges = 0;

    for (const auto& edgeValue : functionMemoryEdges) {
        const auto* edge = edgeValue.getAsObject();
        if (!edge)
            continue;

        auto source = edge->getString("source");
        auto target = edge->getString("target");

        if (!source || !target ||
            allNodeIds.find(source->str()) == allNodeIds.end() ||
            allNodeIds.find(target->str()) == allNodeIds.end()) {
            ++danglingEdges;
        }
    }

    llvm::json::Object metrics;
    metrics["function_count"] = functionCount;
    metrics["activity_node_count"] = activityNodeCount;
    metrics["allocation_count"] = allocationTotal;
    metrics["release_count"] = releaseTotal;
    metrics["warning_count"] = warningTotal;
    metrics["functions_with_allocations"] = functionsWithAllocations;
    metrics["functions_with_warnings"] = functionsWithWarnings;

    llvm::json::Object integrity;
    integrity["validated"] = true;
    integrity["valid"] = danglingEdges == 0;
    integrity["dangling_edges"] = danglingEdges;
    integrity["unique_node_ids"] =
        static_cast<std::int64_t>(allNodeIds.size());

    llvm::json::Object graph;
    graph["schema_version"] = "1.0";
    graph["evidence"] = "static_ast";
    graph["runtime_confirmed"] = false;
    graph["node_count"] =
        static_cast<std::int64_t>(functionMemoryNodes.size());
    graph["edge_count"] =
        static_cast<std::int64_t>(functionMemoryEdges.size());
    graph["metrics"] = std::move(metrics);
    graph["integrity"] = std::move(integrity);
    graph["nodes"] = std::move(functionMemoryNodes);
    graph["edges"] = std::move(functionMemoryEdges);

    output["function_memory_graph"] = std::move(graph);
}


// Combined function-call and memory-behavior graph.
// Original graphs remain unchanged. IDs are namespaced to avoid collisions.
{
    llvm::json::Array combinedNodes;
    llvm::json::Array combinedEdges;

    std::unordered_map<std::string, bool> combinedNodeIds;
    std::unordered_map<std::string, std::string> callNodeIds;
    std::unordered_map<std::string, std::vector<std::string>> memoryNodesByName;
    std::unordered_map<std::string, std::string> memoryIdMap;

    std::int64_t callNodeCount = 0;
    std::int64_t memoryNodeCount = 0;
    std::int64_t callEdgeCount = 0;
    std::int64_t memoryEdgeCount = 0;
    std::int64_t memoryProfileLinks = 0;
    std::int64_t ambiguousFunctionMatches = 0;
    std::int64_t unresolvedFunctionMatches = 0;

    auto addNodeId = [&](const std::string& id) {
        return combinedNodeIds.emplace(id, true).second;
    };

    const auto* callGraph = output.getObject("function_call_graph");
    const auto* memoryGraph = output.getObject("function_memory_graph");

    // Copy call graph function nodes using namespaced IDs.
    if (callGraph) {
        if (const auto* nodes = callGraph->getArray("nodes")) {
            for (const auto& value : *nodes) {
                const auto* source = value.getAsObject();
                if (!source)
                    continue;

                auto name = source->getString("name");
                if (!name)
                    continue;

                const std::string functionName = name->str();
                const std::string id = "call_function:" + functionName;

                if (!addNodeId(id))
                    continue;

                callNodeIds[functionName] = id;

                llvm::json::Object node;
                node["id"] = id;
                node["node_type"] = "call_function";
                node["name"] = functionName;
                node["label"] = functionName;
                node["evidence"] = "static_ast";
                node["runtime_confirmed"] = false;

                if (auto count = source->getInteger("incoming_call_count"))
                    node["incoming_call_count"] = *count;
                if (auto count = source->getInteger("outgoing_call_count"))
                    node["outgoing_call_count"] = *count;

                combinedNodes.push_back(std::move(node));
                ++callNodeCount;
            }
        }
    }

    // Copy memory graph nodes and build an old-ID to new-ID mapping.
    if (memoryGraph) {
        if (const auto* nodes = memoryGraph->getArray("nodes")) {
            for (const auto& value : *nodes) {
                const auto* source = value.getAsObject();
                if (!source)
                    continue;

                auto oldId = source->getString("id");
                auto nodeType = source->getString("node_type");
                if (!oldId || !nodeType)
                    continue;

                const std::string newId = "memory:" + oldId->str();
                if (!addNodeId(newId))
                    continue;

                memoryIdMap[oldId->str()] = newId;

                llvm::json::Object node;
                node["id"] = newId;
                node["node_type"] = nodeType->str();
                node["evidence"] = "static_ast";
                node["runtime_confirmed"] = false;

                for (const char* field : {
                        "label", "function", "file", "activity_type",
                        "count", "event_count", "allocation_count",
                        "release_count", "other_event_count",
                        "warning_count"}) {
                    if (auto textValue = source->getString(field))
                        node[field] = textValue->str();
                    else if (auto integerValue = source->getInteger(field))
                        node[field] = *integerValue;
                }

                if (nodeType->str() == "function_memory") {
                    if (auto function = source->getString("function")) {
                        memoryNodesByName[function->str()].push_back(newId);
                    }
                }

                combinedNodes.push_back(std::move(node));
                ++memoryNodeCount;
            }
        }
    }

    // Copy call edges with namespaced endpoints.
    if (callGraph) {
        if (const auto* edges = callGraph->getArray("edges")) {
            for (const auto& value : *edges) {
                const auto* source = value.getAsObject();
                if (!source)
                    continue;

                auto from = source->getString("source");
                auto to = source->getString("target");
                if (!from || !to)
                    continue;

                auto mappedFrom = callNodeIds.find(from->str());
                auto mappedTo = callNodeIds.find(to->str());

                if (mappedFrom == callNodeIds.end() ||
                    mappedTo == callNodeIds.end())
                    continue;

                llvm::json::Object edge;
                edge["id"] = mappedFrom->second + "->" + mappedTo->second;
                edge["source"] = mappedFrom->second;
                edge["target"] = mappedTo->second;
                edge["edge_type"] = "calls";
                edge["evidence"] = "static_ast";
                edge["runtime_confirmed"] = false;

                if (auto file = source->getString("file"))
                    edge["file"] = file->str();
                if (auto line = source->getInteger("line"))
                    edge["line"] = *line;
                if (auto column = source->getInteger("column"))
                    edge["column"] = *column;

                combinedEdges.push_back(std::move(edge));
                ++callEdgeCount;
            }
        }
    }

    // Copy memory graph edges after remapping their endpoints.
    if (memoryGraph) {
        if (const auto* edges = memoryGraph->getArray("edges")) {
            for (const auto& value : *edges) {
                const auto* source = value.getAsObject();
                if (!source)
                    continue;

                auto from = source->getString("source");
                auto to = source->getString("target");
                if (!from || !to)
                    continue;

                auto mappedFrom = memoryIdMap.find(from->str());
                auto mappedTo = memoryIdMap.find(to->str());

                if (mappedFrom == memoryIdMap.end() ||
                    mappedTo == memoryIdMap.end())
                    continue;

                llvm::json::Object edge;
                edge["id"] = mappedFrom->second + "->" + mappedTo->second;
                edge["source"] = mappedFrom->second;
                edge["target"] = mappedTo->second;
                edge["edge_type"] = "has_memory_activity";
                edge["evidence"] = "static_ast";

                if (auto type = source->getString("edge_type"))
                    edge["original_edge_type"] = type->str();
                if (auto activity = source->getString("activity_type"))
                    edge["activity_type"] = activity->str();
                if (auto count = source->getInteger("count"))
                    edge["count"] = *count;

                combinedEdges.push_back(std::move(edge));
                ++memoryEdgeCount;
            }
        }
    }

    // Link call-graph functions to memory profiles only when the function
    // name maps to exactly one memory function node.
    for (const auto& entry : callNodeIds) {
        auto memoryMatch = memoryNodesByName.find(entry.first);

        if (memoryMatch == memoryNodesByName.end()) {
            ++unresolvedFunctionMatches;
            continue;
        }

        if (memoryMatch->second.size() != 1) {
            ++ambiguousFunctionMatches;
            continue;
        }

        llvm::json::Object edge;
        edge["id"] = entry.second + "->" + memoryMatch->second.front();
        edge["source"] = entry.second;
        edge["target"] = memoryMatch->second.front();
        edge["edge_type"] = "has_memory_profile";
        edge["evidence"] = "static_ast";
        edge["runtime_confirmed"] = false;

        combinedEdges.push_back(std::move(edge));
        ++memoryProfileLinks;
    }

    // Validate node uniqueness and every edge endpoint.
    std::int64_t danglingEdges = 0;

    for (const auto& value : combinedEdges) {
        const auto* edge = value.getAsObject();
        if (!edge) {
            ++danglingEdges;
            continue;
        }

        auto from = edge->getString("source");
        auto to = edge->getString("target");

        if (!from || !to ||
            combinedNodeIds.find(from->str()) == combinedNodeIds.end() ||
            combinedNodeIds.find(to->str()) == combinedNodeIds.end()) {
            ++danglingEdges;
        }
    }

    llvm::json::Object metrics;
    metrics["call_function_node_count"] = callNodeCount;
    metrics["memory_node_count"] = memoryNodeCount;
    metrics["call_edge_count"] = callEdgeCount;
    metrics["memory_activity_edge_count"] = memoryEdgeCount;
    metrics["memory_profile_link_count"] = memoryProfileLinks;
    metrics["ambiguous_function_matches"] = ambiguousFunctionMatches;
    metrics["unresolved_function_matches"] = unresolvedFunctionMatches;

    llvm::json::Object integrity;
    integrity["validated"] = true;
    integrity["valid"] = danglingEdges == 0;
    integrity["dangling_edges"] = danglingEdges;
    integrity["unique_node_count"] =
        static_cast<std::int64_t>(combinedNodeIds.size());

    llvm::json::Object graph;
    graph["schema_version"] = "1.0";
    graph["evidence"] = "static_ast";
    graph["runtime_confirmed"] = false;
    graph["node_count"] =
        static_cast<std::int64_t>(combinedNodes.size());
    graph["edge_count"] =
        static_cast<std::int64_t>(combinedEdges.size());
    graph["metrics"] = std::move(metrics);
    graph["integrity"] = std::move(integrity);
    graph["nodes"] = std::move(combinedNodes);
    graph["edges"] = std::move(combinedEdges);

    output["function_execution_memory_graph"] = std::move(graph);
}

llvm::json::Object memorySummary;
    memorySummary["evidence"] = "static_ast";
    memorySummary["runtime_confirmed"] = false;
    memorySummary["analysis_scope"] =
        "AST-observed allocation and release operations; static source evidence only";
    memorySummary["total_event_count"] =
        static_cast<std::int64_t>(AllocationEvents.size());
    memorySummary["allocation_count"] = allocationCount;
    memorySummary["release_count"] = releaseCount;
    memorySummary["other_event_count"] = otherEventCount;
    memorySummary["warning_count"] =
        static_cast<std::int64_t>(memoryWarnings.size());
    memorySummary["allocation_operations"] =
        std::move(allocationOperations);
    memorySummary["release_operations"] =
        std::move(releaseOperations);
    memorySummary["warning_categories"] =
        std::move(warningCategories);

    
struct VariableMemoryStats {
    std::string file;
    std::string function;
    std::string variable;
    std::int64_t allocations = 0;
    std::int64_t reallocations = 0;
    std::int64_t releases = 0;
    std::int64_t eventCount = 0;
    std::int64_t warningCount = 0;
    std::string status = "observed";
    llvm::json::Array events;
    std::unordered_map<std::string, std::int64_t> warningKinds;
};

std::unordered_map<std::string, VariableMemoryStats> variableStats;

auto getVariableStats = [&](
    const std::string& file,
    const std::string& function,
    const std::string& variable) -> VariableMemoryStats& {

    const std::string key =
        file + "|" + function + "|" + variable;

    auto& stats = variableStats[key];
    stats.file = file;
    stats.function = function;
    stats.variable = variable;
    return stats;
};

for (const auto& value : AllocationEvents) {
    const auto* event = value.getAsObject();
    if (!event)
        continue;

    auto function = event->getString("function");
    auto operation = event->getString("operation");
    const auto* location = event->getObject("location");

    if (!function || !operation || !location)
        continue;

    auto file = location->getString("file");
    if (!file)
        continue;

    auto owner = event->getString("owner_variable");
    auto released = event->getString("released_variable");

    const bool isRelease =
        operation->str() == "delete" ||
        operation->str() == "delete_array" ||
        operation->str() == "free";

    const std::string variable =
        isRelease
            ? (released ? released->str() : "")
            : (owner ? owner->str() : "");

    if (variable.empty())
        continue;

    auto& stats = getVariableStats(
        file->str(), function->str(), variable
    );

    ++stats.eventCount;

    const std::string op = operation->str();
    std::string role = "other";

    if (op == "new" || op == "new_array" ||
        op == "malloc" || op == "calloc") {
        ++stats.allocations;
        role = "allocation";
    } else if (op == "realloc") {
        ++stats.reallocations;
        role = "reallocation";
    } else if (isRelease) {
        ++stats.releases;
        role = "release";
    }

    llvm::json::Object detail;
    detail["operation"] = op;
    detail["role"] = role;

    if (auto family = event->getString("family"))
        detail["family"] = family->str();

    llvm::json::Object eventLocation;
    if (auto locationFile = location->getString("file"))
        eventLocation["file"] = locationFile->str();
    if (auto line = location->getInteger("line"))
        eventLocation["line"] = *line;
    if (auto column = location->getInteger("column"))
        eventLocation["column"] = *column;

    detail["location"] = std::move(eventLocation);
    stats.events.push_back(std::move(detail));
}

for (const auto& value : memoryWarnings) {
    const auto* warning = value.getAsObject();
    if (!warning)
        continue;

    auto function = warning->getString("function");
    auto variable = warning->getString("variable");
    auto kind = warning->getString("kind");
    const auto* location = warning->getObject("location");

    if (!function || !variable || !kind || !location)
        continue;

    auto file = location->getString("file");
    if (!file)
        continue;

    auto& stats = getVariableStats(
        file->str(), function->str(), variable->str()
    );

    ++stats.warningCount;
    ++stats.warningKinds[kind->str()];

    if (kind->str() == "allocator_mismatch")
        stats.status = "allocator_mismatch";
    else if (kind->str() == "double_release")
        stats.status = "double_release";
    else if (kind->str() == "pointer_reassigned_before_release")
        stats.status = "reassigned_before_release";
    else if (kind->str() == "potential_unreleased_allocation" &&
             stats.status == "observed")
        stats.status = "potentially_unreleased";
}

llvm::json::Array variableSummaries;

for (auto& entry : variableStats) {
    auto& stats = entry.second;

    if (stats.status == "observed") {
        if (stats.allocations > 0 && stats.releases > 0)
            stats.status = "release_observed";
        else if (stats.allocations > 0)
            stats.status = "no_release_observed";
        else if (stats.releases > 0)
            stats.status = "release_without_tracked_allocation";
    }

    llvm::json::Object warningCategories;
    for (const auto& category : stats.warningKinds)
        warningCategories[category.first] = category.second;

    llvm::json::Object variableSummary;
    variableSummary["file"] = stats.file;
    variableSummary["function"] = stats.function;
    variableSummary["variable"] = stats.variable;
    variableSummary["status"] = stats.status;
    variableSummary["event_count"] = stats.eventCount;
    variableSummary["allocation_count"] = stats.allocations;
    variableSummary["reallocation_count"] = stats.reallocations;
    variableSummary["release_count"] = stats.releases;
    variableSummary["warning_count"] = stats.warningCount;
    variableSummary["warning_categories"] =
        std::move(warningCategories);
    variableSummary["events"] = std::move(stats.events);

    variableSummaries.push_back(std::move(variableSummary));
}


// Build a frontend-ready graph from the variable lifecycle summaries.
llvm::json::Array graphNodes;
llvm::json::Array graphEdges;

std::unordered_map<std::string, std::string> variableNodeIds;

auto makeVariableKey = [](
    const std::string& file,
    const std::string& function,
    const std::string& variable) {
    return file + "|" + function + "|" + variable;
};

for (const auto& value : variableSummaries) {
    const auto* variable = value.getAsObject();
    if (!variable)
        continue;

    auto file = variable->getString("file");
    auto function = variable->getString("function");
    auto name = variable->getString("variable");
    auto status = variable->getString("status");

    if (!file || !function || !name)
        continue;

    const std::string key =
        makeVariableKey(file->str(), function->str(), name->str());

    const std::string variableId = "variable:" + key;
    variableNodeIds[key] = variableId;

    llvm::json::Object variableNode;
    variableNode["id"] = variableId;
    variableNode["node_type"] = "memory_variable";
    variableNode["label"] = name->str();
    variableNode["file"] = file->str();
    variableNode["function"] = function->str();
    variableNode["status"] = status ? status->str() : "observed";
    variableNode["evidence"] = "static_ast";
    graphNodes.push_back(std::move(variableNode));

    const auto* events = variable->getArray("events");
    if (!events)
        continue;

    std::int64_t eventIndex = 0;

    for (const auto& eventValue : *events) {
        const auto* event = eventValue.getAsObject();
        if (!event)
            continue;

        auto operation = event->getString("operation");
        auto role = event->getString("role");

        if (!operation || !role)
            continue;

        const std::string eventId =
            variableId + ":event:" + std::to_string(eventIndex++);

        llvm::json::Object eventNode;
        eventNode["id"] = eventId;
        eventNode["node_type"] = "memory_event";
        eventNode["label"] = operation->str();
        eventNode["operation"] = operation->str();
        eventNode["role"] = role->str();
        eventNode["file"] = file->str();
        eventNode["function"] = function->str();
        eventNode["variable"] = name->str();
        eventNode["evidence"] = "static_ast";

        if (auto family = event->getString("family"))
            eventNode["family"] = family->str();

        if (const auto* location = event->getObject("location")) {
            llvm::json::Object copiedLocation;

            if (auto locationFile = location->getString("file"))
                copiedLocation["file"] = locationFile->str();

            if (auto line = location->getInteger("line"))
                copiedLocation["line"] = *line;

            if (auto column = location->getInteger("column"))
                copiedLocation["column"] = *column;

            eventNode["location"] = std::move(copiedLocation);
        }

        graphNodes.push_back(std::move(eventNode));

        llvm::json::Object edge;
        edge["id"] = variableId + "->" + eventId;
        edge["source"] = variableId;
        edge["target"] = eventId;
        edge["edge_type"] = "has_memory_event";
        graphEdges.push_back(std::move(edge));
    }
}

// Attach each warning to its corresponding variable node.
std::int64_t warningIndex = 0;

for (const auto& warningValue : memoryWarnings) {
    const auto* warning = warningValue.getAsObject();
    if (!warning)
        continue;

    auto file = warning->getObject("location");
    auto function = warning->getString("function");
    auto variable = warning->getString("variable");
    auto kind = warning->getString("kind");

    if (!file || !function || !variable || !kind)
        continue;

    auto fileName = file->getString("file");
    if (!fileName)
        continue;

    const std::string key = makeVariableKey(
        fileName->str(), function->str(), variable->str()
    );

    auto variableEntry = variableNodeIds.find(key);
    if (variableEntry == variableNodeIds.end())
        continue;

    const std::string warningId =
        "memory_warning:" + std::to_string(warningIndex++);

    llvm::json::Object warningNode;
    warningNode["id"] = warningId;
    warningNode["node_type"] = "memory_warning";
    warningNode["label"] = kind->str();
    warningNode["warning_kind"] = kind->str();
    warningNode["variable"] = variable->str();
    warningNode["function"] = function->str();
    warningNode["file"] = fileName->str();
    warningNode["evidence"] = "static_ast";

    if (auto severity = warning->getString("severity"))
        warningNode["severity"] = severity->str();

    if (auto message = warning->getString("message"))
        warningNode["message"] = message->str();

    graphNodes.push_back(std::move(warningNode));

    llvm::json::Object edge;
    edge["id"] = variableEntry->second + "->" + warningId;
    edge["source"] = variableEntry->second;
    edge["target"] = warningId;
    edge["edge_type"] = "has_memory_warning";
    graphEdges.push_back(std::move(edge));
}

llvm::json::Object lifecycleGraph;
lifecycleGraph["evidence"] = "static_ast";
lifecycleGraph["runtime_confirmed"] = false;
lifecycleGraph["node_count"] =
    static_cast<std::int64_t>(graphNodes.size());
lifecycleGraph["edge_count"] =
    static_cast<std::int64_t>(graphEdges.size());
lifecycleGraph["nodes"] = std::move(graphNodes);
lifecycleGraph["edges"] = std::move(graphEdges);

memorySummary["lifecycle_graph"] = std::move(lifecycleGraph);

memorySummary["variable_summaries"] = std::move(variableSummaries);
memorySummary["function_summaries"] = std::move(functionSummaries);
output["memory_summary"] = std::move(memorySummary);
    output["memory_warnings"] = std::move(memoryWarnings);
    output["allocation_events"] = std::move(AllocationEvents);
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

    
// Unified graph: combine compiler-derived type dependencies
// with the statically observed memory lifecycle graph.
llvm::json::Array projectNodes;
llvm::json::Array projectEdges;

std::unordered_map<std::string, std::string> projectNodeIds;

std::int64_t skippedDependencyEdges = 0;

if (const auto* typeNodes = output.getArray("type_nodes")) {
    for (const auto& value : *typeNodes) {
        const auto* node = value.getAsObject();
        if (!node)
            continue;

        auto id = node->getString("id");
        auto name = node->getString("name");
        auto kind = node->getString("kind");

        if (!id || !name || !kind)
            continue;

        const std::string unifiedId = "type:" + id->str();
        projectNodeIds[id->str()] = unifiedId;

        llvm::json::Object unifiedNode;
        unifiedNode["id"] = unifiedId;
        unifiedNode["node_type"] = "project_type";
        unifiedNode["label"] = name->str();
        unifiedNode["kind"] = kind->str();
        unifiedNode["source_graph"] = "dependency_graph";
        unifiedNode["evidence"] = "clang_ast";

        if (auto count = node->getInteger("source_file_count"))
            unifiedNode["source_file_count"] = *count;

        projectNodes.push_back(std::move(unifiedNode));
    }
}

if (const auto* dependencies =
        output.getArray("type_dependencies")) {

    for (const auto& value : *dependencies) {
        const auto* dependency = value.getAsObject();
        if (!dependency)
            continue;

        auto sourceId = dependency->getString("source_type_id");
        auto targetId = dependency->getString("target_type_id");
        auto relationship = dependency->getString("relationship");

        if (!sourceId || !targetId || !relationship)
            continue;

        auto sourceNode = projectNodeIds.find(sourceId->str());
        auto targetNode = projectNodeIds.find(targetId->str());

        if (sourceNode == projectNodeIds.end() ||
            targetNode == projectNodeIds.end()) {
            ++skippedDependencyEdges;
            continue;
        }

        llvm::json::Object edge;
        edge["id"] =
            sourceNode->second + "->" + targetNode->second +
            ":" + relationship->str();
        edge["source"] = sourceNode->second;
        edge["target"] = targetNode->second;
        edge["edge_type"] = "type_dependency";
        edge["relationship"] = relationship->str();
        edge["source_graph"] = "dependency_graph";

        projectEdges.push_back(std::move(edge));
    }
}

if (const auto* memorySummary = output.getObject("memory_summary")) {
    if (const auto* lifecycle =
            memorySummary->getObject("lifecycle_graph")) {

        std::unordered_map<std::string, std::string> memoryNodeIds;

        if (const auto* nodes = lifecycle->getArray("nodes")) {
            for (const auto& value : *nodes) {
                const auto* node = value.getAsObject();
                if (!node)
                    continue;

                auto id = node->getString("id");
                auto nodeType = node->getString("node_type");

                if (!id || !nodeType)
                    continue;

                const std::string unifiedId = "memory:" + id->str();
                memoryNodeIds[id->str()] = unifiedId;

                llvm::json::Object unifiedNode;
                unifiedNode["id"] = unifiedId;
                unifiedNode["node_type"] = nodeType->str();
                unifiedNode["source_graph"] = "memory_lifecycle_graph";
                unifiedNode["evidence"] = "static_ast";

                const char* stringFields[] = {
                    "label", "kind", "status", "operation",
                    "role", "warning_kind", "severity",
                    "message", "file", "function", "variable"
                };

                for (const char* field : stringFields) {
                    if (auto fieldValue = node->getString(field))
                        unifiedNode[field] = fieldValue->str();
                }

                projectNodes.push_back(std::move(unifiedNode));
            }
        }

        if (const auto* edges = lifecycle->getArray("edges")) {
            for (const auto& value : *edges) {
                const auto* edge = value.getAsObject();
                if (!edge)
                    continue;

                auto sourceId = edge->getString("source");
                auto targetId = edge->getString("target");
                auto edgeType = edge->getString("edge_type");

                if (!sourceId || !targetId || !edgeType)
                    continue;

                auto sourceNode = memoryNodeIds.find(sourceId->str());
                auto targetNode = memoryNodeIds.find(targetId->str());

                if (sourceNode == memoryNodeIds.end() ||
                    targetNode == memoryNodeIds.end())
                    continue;

                llvm::json::Object unifiedEdge;
                unifiedEdge["id"] =
                    sourceNode->second + "->" + targetNode->second;
                unifiedEdge["source"] = sourceNode->second;
                unifiedEdge["target"] = targetNode->second;
                unifiedEdge["edge_type"] = edgeType->str();
                unifiedEdge["source_graph"] = "memory_lifecycle_graph";

                projectEdges.push_back(std::move(unifiedEdge));
            }
        }
    }
}


// Add source-variable nodes and connect them to uniquely resolved types.
auto normalizeGraphType = [](std::string type) {
    const std::string qualifiers[] = {
        "const ", "volatile ", "struct ", "class ", "union "
    };

    for (const auto& qualifier : qualifiers) {
        std::size_t position = 0;
        while ((position = type.find(qualifier, position)) !=
               std::string::npos) {
            type.erase(position, qualifier.size());
        }
    }

    // Remove pointer/reference markers and array suffixes.
    type.erase(
        std::remove_if(type.begin(), type.end(),
            [](unsigned char character) {
                return character == '*' ||
                       character == '&' ||
                       character == ' ';
            }),
        type.end()
    );

    const auto arrayPosition = type.find('[');
    if (arrayPosition != std::string::npos)
        type.erase(arrayPosition);

    return type;
};

std::unordered_map<std::string, std::vector<std::string>>
    typeIdsByNormalizedName;

for (const auto& nodeValue : projectNodes) {
    const auto* node = nodeValue.getAsObject();
    if (!node)
        continue;

    auto nodeType = node->getString("node_type");
    auto label = node->getString("label");
    auto id = node->getString("id");

    if (!nodeType || !label || !id ||
        nodeType->str() != "project_type")
        continue;

    const std::string normalized =
        normalizeGraphType(label->str());

    if (!normalized.empty())
        typeIdsByNormalizedName[normalized].push_back(id->str());
}

struct SourceVariableNode {
    std::string id;
    std::string file;
    std::string function;
    std::string name;
};

std::vector<SourceVariableNode> sourceVariableNodes;
std::int64_t sourceVariableIndex = 0;

auto firstString = [](
    const llvm::json::Object& object,
    std::initializer_list<const char*> keys) -> std::string {

    for (const char* key : keys) {
        if (auto value = object.getString(key))
            return value->str();
    }

    return "";
};

if (const auto* variables = output.getArray("variables")) {
    for (const auto& value : *variables) {
        const auto* variable = value.getAsObject();
        if (!variable)
            continue;

        const std::string name =
            firstString(*variable, {"name", "variable"});

        const std::string type =
            firstString(*variable, {"type", "type_name", "qualified_type"});

        if (name.empty())
            continue;

        std::string file =
            firstString(*variable, {"file", "source_file"});

        if (const auto* location = variable->getObject("location")) {
            if (auto locationFile = location->getString("file"))
                file = locationFile->str();
        }

        const std::string function =
            firstString(*variable, {"function", "function_name"});

        const std::string id =
            "source_variable:" + std::to_string(sourceVariableIndex++) +
            ":" + file + ":" + function + ":" + name;

        llvm::json::Object variableNode;
        variableNode["id"] = id;
        variableNode["node_type"] = "project_variable";
        variableNode["label"] = name;
        variableNode["name"] = name;
        variableNode["declared_type"] = type;
        variableNode["file"] = file;
        variableNode["function"] = function;
        variableNode["source_graph"] = "clang_variable_declarations";
        variableNode["evidence"] = "clang_ast";

        const std::string normalizedType =
            normalizeGraphType(type);

        std::string resolvedTypeId;

        auto typeMatch = typeIdsByNormalizedName.find(normalizedType);

        if (!normalizedType.empty() &&
            typeMatch != typeIdsByNormalizedName.end() &&
            typeMatch->second.size() == 1) {

            resolvedTypeId = typeMatch->second.front();
            variableNode["type_resolution"] = "unique";
            variableNode["resolved_type_node"] = resolvedTypeId;
        } else if (!normalizedType.empty() &&
                   typeMatch != typeIdsByNormalizedName.end()) {
            variableNode["type_resolution"] = "ambiguous";
        } else {
            variableNode["type_resolution"] = "unresolved";
        }

        projectNodes.push_back(std::move(variableNode));

        if (!resolvedTypeId.empty()) {
            llvm::json::Object typeEdge;
            typeEdge["id"] = id + "->" + resolvedTypeId +
                             ":declared_as_type";
            typeEdge["source"] = id;
            typeEdge["target"] = resolvedTypeId;
            typeEdge["edge_type"] = "declared_as_type";
            typeEdge["source_graph"] = "clang_variable_declarations";
            projectEdges.push_back(std::move(typeEdge));
        }

        sourceVariableNodes.push_back({
            id, file, function, name
        });
    }
}

// Connect source declarations to matching memory lifecycle variables.
for (const auto& sourceVariable : sourceVariableNodes) {
    for (const auto& nodeValue : projectNodes) {
        const auto* node = nodeValue.getAsObject();
        if (!node)
            continue;

        auto nodeType = node->getString("node_type");
        if (!nodeType ||
            nodeType->str() != "memory_variable")
            continue;

        auto name = node->getString("label");
        auto file = node->getString("file");
        auto function = node->getString("function");
        auto memoryId = node->getString("id");

        if (!name || !file || !function || !memoryId)
            continue;

        if (name->str() != sourceVariable.name)
            continue;

        // File paths may be absolute in one AST record and relative in
        // another. Compare filenames when full paths differ.
        if (!sourceVariable.file.empty() && !file->str().empty() &&
            sourceVariable.file != file->str()) {

            const auto sourceSlash =
                sourceVariable.file.find_last_of("/\\\\");
            const auto memorySlash =
                file->str().find_last_of("/\\\\");

            const std::string sourceBasename =
                sourceSlash == std::string::npos
                    ? sourceVariable.file
                    : sourceVariable.file.substr(sourceSlash + 1);

            const std::string memoryBasename =
                memorySlash == std::string::npos
                    ? file->str()
                    : file->str().substr(memorySlash + 1);

            if (sourceBasename != memoryBasename)
                continue;
        }

        // Missing function metadata is not a reason to discard an
        // otherwise matching declaration. Compare when both are known.
        if (!sourceVariable.function.empty() &&
            !function->str().empty() &&
            function->str() != sourceVariable.function)
            continue;

        llvm::json::Object edge;
        edge["id"] = sourceVariable.id + "->" +
                     memoryId->str() + ":has_memory_lifecycle";
        edge["source"] = sourceVariable.id;
        edge["target"] = memoryId->str();
        edge["edge_type"] = "has_memory_lifecycle";
        edge["source_graph"] = "unified_project_graph";

        projectEdges.push_back(std::move(edge));
    }
}

llvm::json::Object projectGraph;
projectGraph["schema_version"] = "1.0";
projectGraph["evidence"] = "static_analysis";
projectGraph["runtime_confirmed"] = false;
projectGraph["node_count"] =
    static_cast<std::int64_t>(projectNodes.size());
projectGraph["edge_count"] =
    static_cast<std::int64_t>(projectEdges.size());
projectGraph["skipped_dependency_edges"] = skippedDependencyEdges;

// Validate graph identity and references before transferring graph arrays.
std::unordered_map<std::string, std::int64_t> nodeCounts;
std::unordered_map<std::string, std::int64_t> edgeCounts;
std::unordered_map<std::string, bool> knownNodeIds;

std::int64_t duplicateNodeIds = 0;
std::int64_t unresolvedTypes = 0;
std::int64_t ambiguousTypes = 0;
std::int64_t resolvedVariables = 0;
std::int64_t danglingEdges = 0;

for (const auto& value : projectNodes) {
    const auto* node = value.getAsObject();
    if (!node)
        continue;

    auto id = node->getString("id");
    auto type = node->getString("node_type");

    if (!id || !type)
        continue;

    if (knownNodeIds.find(id->str()) != knownNodeIds.end()) {
        ++duplicateNodeIds;
    } else {
        knownNodeIds[id->str()] = true;
    }

    ++nodeCounts[type->str()];

    if (type->str() == "project_variable") {
        auto resolution = node->getString("type_resolution");

        if (resolution) {
            if (resolution->str() == "unresolved")
                ++unresolvedTypes;
            else if (resolution->str() == "ambiguous")
                ++ambiguousTypes;
            else if (resolution->str() == "unique")
                ++resolvedVariables;
        }
    }
}

for (const auto& value : projectEdges) {
    const auto* edge = value.getAsObject();
    if (!edge)
        continue;

    auto sourceId = edge->getString("source");
    auto targetId = edge->getString("target");
    auto type = edge->getString("edge_type");

    if (!sourceId || !targetId || !type)
        continue;

    ++edgeCounts[type->str()];

    if (knownNodeIds.find(sourceId->str()) == knownNodeIds.end() ||
        knownNodeIds.find(targetId->str()) == knownNodeIds.end()) {
        ++danglingEdges;
    }
}

llvm::json::Object nodeCategoryCounts;
for (const auto& entry : nodeCounts)
    nodeCategoryCounts[entry.first] = entry.second;

llvm::json::Object edgeCategoryCounts;
for (const auto& entry : edgeCounts)
    edgeCategoryCounts[entry.first] = entry.second;

llvm::json::Object integrity;
integrity["validated"] = true;
integrity["valid"] =
    duplicateNodeIds == 0 && danglingEdges == 0;

integrity["node_category_counts"] =
    std::move(nodeCategoryCounts);
integrity["edge_category_counts"] =
    std::move(edgeCategoryCounts);

integrity["duplicate_node_ids"] = duplicateNodeIds;
integrity["dangling_edges"] = danglingEdges;

integrity["source_variables_with_unique_type"] =
    resolvedVariables;
integrity["source_variables_with_ambiguous_type"] =
    ambiguousTypes;
integrity["source_variables_with_unresolved_type"] =
    unresolvedTypes;

integrity["type_resolution_scope"] =
    "Unique normalized type-name matches only; unresolved and ambiguous matches remain unlinked.";

projectGraph["integrity"] = std::move(integrity);

projectGraph["nodes"] = std::move(projectNodes);
projectGraph["edges"] = std::move(projectEdges);

output["pointer_events"] = std::move(PointerEvents);
output["pointer_relationships"] = std::move(PointerRelationships);
output["pointer_call_flows"] = std::move(PointerCallFlows);
output["pointer_warnings"] = std::move(PointerWarnings);

output["project_graph"] = std::move(projectGraph);

llvm::outs() << llvm::formatv(
        "{0:2}\n",
        llvm::json::Value(std::move(output))
    );

    return result;
}
