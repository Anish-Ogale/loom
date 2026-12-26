; ModuleID = 'tests/ir_lowering/templates_concepts.cpp'
source_filename = "tests/ir_lowering/templates_concepts.cpp"
target datalayout = "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128"
target triple = "x86_64-pc-linux-gnu"

$_Z3addIiET_S0_S0_ = comdat any

$_Z3addIdET_S0_S0_ = comdat any

$_Z4addcITk7AddableiET_S0_S0_ = comdat any

$_Z2sqi = comdat any

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define dso_local noundef i32 @_Z14templates_demov() #0 !dbg !15 {
  %1 = call noundef i32 @_Z3addIiET_S0_S0_(i32 noundef 1, i32 noundef 2), !dbg !17
  %2 = call noundef double @_Z3addIdET_S0_S0_(double noundef 1.500000e+00, double noundef 2.500000e+00), !dbg !18
  %3 = fptosi double %2 to i32, !dbg !18
  %4 = add nsw i32 %1, %3, !dbg !19
  %5 = call noundef i32 @_Z4addcITk7AddableiET_S0_S0_(i32 noundef 3, i32 noundef 4), !dbg !20
  %6 = add nsw i32 %4, %5, !dbg !21
  %7 = call noundef i32 @_Z2sqi(i32 noundef 7), !dbg !22
  %8 = add nsw i32 %6, %7, !dbg !23
  %9 = add nsw i32 %8, 36, !dbg !24
  ret i32 %9, !dbg !25
}

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define linkonce_odr dso_local noundef i32 @_Z3addIiET_S0_S0_(i32 noundef %0, i32 noundef %1) #0 comdat !dbg !26 {
  %3 = alloca i32, align 4
  %4 = alloca i32, align 4
  store i32 %0, ptr %3, align 4
    #dbg_declare(ptr %3, !32, !DIExpression(), !33)
  store i32 %1, ptr %4, align 4
    #dbg_declare(ptr %4, !34, !DIExpression(), !35)
  %5 = load i32, ptr %3, align 4, !dbg !36
  %6 = load i32, ptr %4, align 4, !dbg !37
  %7 = add nsw i32 %5, %6, !dbg !38
  ret i32 %7, !dbg !39
}

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define linkonce_odr dso_local noundef double @_Z3addIdET_S0_S0_(double noundef %0, double noundef %1) #0 comdat !dbg !40 {
  %3 = alloca double, align 8
  %4 = alloca double, align 8
  store double %0, ptr %3, align 8
    #dbg_declare(ptr %3, !46, !DIExpression(), !47)
  store double %1, ptr %4, align 8
    #dbg_declare(ptr %4, !48, !DIExpression(), !49)
  %5 = load double, ptr %3, align 8, !dbg !50
  %6 = load double, ptr %4, align 8, !dbg !51
  %7 = fadd double %5, %6, !dbg !52
  ret double %7, !dbg !53
}

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define linkonce_odr dso_local noundef i32 @_Z4addcITk7AddableiET_S0_S0_(i32 noundef %0, i32 noundef %1) #0 comdat !dbg !54 {
  %3 = alloca i32, align 4
  %4 = alloca i32, align 4
  store i32 %0, ptr %3, align 4
    #dbg_declare(ptr %3, !55, !DIExpression(), !56)
  store i32 %1, ptr %4, align 4
    #dbg_declare(ptr %4, !57, !DIExpression(), !58)
  %5 = load i32, ptr %3, align 4, !dbg !59
  %6 = load i32, ptr %4, align 4, !dbg !60
  %7 = add nsw i32 %5, %6, !dbg !61
  ret i32 %7, !dbg !62
}

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define linkonce_odr dso_local noundef i32 @_Z2sqi(i32 noundef %0) #0 comdat !dbg !63 {
  %2 = alloca i32, align 4
  store i32 %0, ptr %2, align 4
    #dbg_declare(ptr %2, !66, !DIExpression(), !67)
  %3 = load i32, ptr %2, align 4, !dbg !68
  %4 = load i32, ptr %2, align 4, !dbg !69
  %5 = mul nsw i32 %3, %4, !dbg !70
  ret i32 %5, !dbg !71
}

attributes #0 = { mustprogress noinline nounwind sspstrong uwtable "frame-pointer"="all" "min-legal-vector-width"="0" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "target-cpu"="x86-64" "target-features"="+cmov,+cx8,+fxsr,+mmx,+sse,+sse2,+x87" "tune-cpu"="generic" }

!llvm.dbg.cu = !{!0}
!llvm.module.flags = !{!8, !9, !10, !11, !12, !13}
!llvm.ident = !{!14}

!0 = distinct !DICompileUnit(language: DW_LANG_C_plus_plus_14, file: !1, producer: "clang version 23.1.5", isOptimized: false, runtimeVersion: 0, emissionKind: FullDebug, retainedTypes: !2, globals: !4, splitDebugInlining: false, nameTableKind: None)
!1 = !DIFile(filename: "tests/ir_lowering/templates_concepts.cpp", directory: "/home/anishogale/loom", checksumkind: CSK_MD5, checksum: "b1539aa893b76221092bdfc0a8e2f3cc")
!2 = !{!3}
!3 = !DIBasicType(name: "int", size: 32, encoding: DW_ATE_signed)
!4 = !{!5}
!5 = !DIGlobalVariableExpression(var: !6, expr: !DIExpression(DW_OP_constu, 36, DW_OP_stack_value))
!6 = distinct !DIGlobalVariable(name: "kComputed", scope: !0, file: !1, line: 30, type: !7, isLocal: true, isDefinition: true)
!7 = !DIDerivedType(tag: DW_TAG_const_type, baseType: !3)
!8 = !{i32 7, !"Dwarf Version", i32 5}
!9 = !{i32 2, !"Debug Info Version", i32 3}
!10 = !{i32 8, !"PIC Level", i32 2}
!11 = !{i32 7, !"PIE Level", i32 2}
!12 = !{i32 7, !"uwtable", i32 2}
!13 = !{i32 7, !"frame-pointer", i32 2}
!14 = !{!"clang version 23.1.5"}
!15 = distinct !DISubprogram(name: "templates_demo", linkageName: "_Z14templates_demov", scope: !1, file: !1, line: 32, type: !16, scopeLine: 32, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0)
!16 = !DISubroutineType(types: !2)
!17 = !DILocation(line: 33, column: 10, scope: !15)
!18 = !DILocation(line: 33, column: 39, scope: !15)
!19 = !DILocation(line: 33, column: 20, scope: !15)
!20 = !DILocation(line: 33, column: 56, scope: !15)
!21 = !DILocation(line: 33, column: 54, scope: !15)
!22 = !DILocation(line: 33, column: 69, scope: !15)
!23 = !DILocation(line: 33, column: 67, scope: !15)
!24 = !DILocation(line: 33, column: 75, scope: !15)
!25 = !DILocation(line: 33, column: 3, scope: !15)
!26 = distinct !DISubprogram(name: "add<int>", linkageName: "_Z3addIiET_S0_S0_", scope: !1, file: !1, line: 9, type: !27, scopeLine: 9, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, templateParams: !30, retainedNodes: !29)
!27 = !DISubroutineType(types: !28)
!28 = !{!3, !3, !3}
!29 = !{}
!30 = !{!31}
!31 = !DITemplateTypeParameter(name: "T", type: !3)
!32 = !DILocalVariable(name: "a", arg: 1, scope: !26, file: !1, line: 9, type: !3)
!33 = !DILocation(line: 9, column: 9, scope: !26)
!34 = !DILocalVariable(name: "b", arg: 2, scope: !26, file: !1, line: 9, type: !3)
!35 = !DILocation(line: 9, column: 14, scope: !26)
!36 = !DILocation(line: 10, column: 10, scope: !26)
!37 = !DILocation(line: 10, column: 14, scope: !26)
!38 = !DILocation(line: 10, column: 12, scope: !26)
!39 = !DILocation(line: 10, column: 3, scope: !26)
!40 = distinct !DISubprogram(name: "add<double>", linkageName: "_Z3addIdET_S0_S0_", scope: !1, file: !1, line: 9, type: !41, scopeLine: 9, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, templateParams: !44, retainedNodes: !29)
!41 = !DISubroutineType(types: !42)
!42 = !{!43, !43, !43}
!43 = !DIBasicType(name: "double", size: 64, encoding: DW_ATE_float)
!44 = !{!45}
!45 = !DITemplateTypeParameter(name: "T", type: !43)
!46 = !DILocalVariable(name: "a", arg: 1, scope: !40, file: !1, line: 9, type: !43)
!47 = !DILocation(line: 9, column: 9, scope: !40)
!48 = !DILocalVariable(name: "b", arg: 2, scope: !40, file: !1, line: 9, type: !43)
!49 = !DILocation(line: 9, column: 14, scope: !40)
!50 = !DILocation(line: 10, column: 10, scope: !40)
!51 = !DILocation(line: 10, column: 14, scope: !40)
!52 = !DILocation(line: 10, column: 12, scope: !40)
!53 = !DILocation(line: 10, column: 3, scope: !40)
!54 = distinct !DISubprogram(name: "addc<int>", linkageName: "_Z4addcITk7AddableiET_S0_S0_", scope: !1, file: !1, line: 17, type: !27, scopeLine: 17, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, templateParams: !30, retainedNodes: !29)
!55 = !DILocalVariable(name: "a", arg: 1, scope: !54, file: !1, line: 17, type: !3)
!56 = !DILocation(line: 17, column: 10, scope: !54)
!57 = !DILocalVariable(name: "b", arg: 2, scope: !54, file: !1, line: 17, type: !3)
!58 = !DILocation(line: 17, column: 15, scope: !54)
!59 = !DILocation(line: 18, column: 10, scope: !54)
!60 = !DILocation(line: 18, column: 14, scope: !54)
!61 = !DILocation(line: 18, column: 12, scope: !54)
!62 = !DILocation(line: 18, column: 3, scope: !54)
!63 = distinct !DISubprogram(name: "sq", linkageName: "_Z2sqi", scope: !1, file: !1, line: 21, type: !64, scopeLine: 21, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, retainedNodes: !29)
!64 = !DISubroutineType(types: !65)
!65 = !{!3, !3}
!66 = !DILocalVariable(name: "x", arg: 1, scope: !63, file: !1, line: 21, type: !3)
!67 = !DILocation(line: 21, column: 22, scope: !63)
!68 = !DILocation(line: 22, column: 10, scope: !63)
!69 = !DILocation(line: 22, column: 14, scope: !63)
!70 = !DILocation(line: 22, column: 12, scope: !63)
!71 = !DILocation(line: 22, column: 3, scope: !63)
