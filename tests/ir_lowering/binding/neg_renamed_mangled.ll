; ModuleID = 'tests/ir_lowering/references_exclusive.cpp'
source_filename = "tests/ir_lowering/references_exclusive.cpp"
target datalayout = "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128"
target triple = "x86_64-pc-linux-gnu"

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define dso_local void @_Z4incrRi(ptr noundef nonnull align 4 dereferenceable(4) %0) #0 !dbg !9 {
  %2 = alloca ptr, align 8
  store ptr %0, ptr %2, align 8
    #dbg_declare(ptr %2, !15, !DIExpression(), !16)
  %3 = load ptr, ptr %2, align 8, !dbg !17, !nonnull !14, !align !18
  %4 = load i32, ptr %3, align 4, !dbg !17
  %5 = add nsw i32 %4, 1, !dbg !19
  %6 = load ptr, ptr %2, align 8, !dbg !20, !nonnull !14, !align !18
  store i32 %5, ptr %6, align 4, !dbg !21
  ret void, !dbg !22
}

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define dso_local noundef i32 @_Z12multi_returnRib_XCORRUPT(ptr noundef nonnull align 4 dereferenceable(4) %0, i1 noundef zeroext %1) #0 !dbg !23 {
  %3 = alloca i32, align 4
  %4 = alloca ptr, align 8
  %5 = alloca i8, align 1
  store ptr %0, ptr %4, align 8
    #dbg_declare(ptr %4, !27, !DIExpression(), !28)
  %6 = zext i1 %1 to i8
  store i8 %6, ptr %5, align 1
    #dbg_declare(ptr %5, !29, !DIExpression(), !30)
  %7 = load i8, ptr %5, align 1, !dbg !31
  %8 = icmp ne i8 %7, 0, !dbg !31
  br i1 %8, label %9, label %11, !dbg !31

9:                                                ; preds = %2
  %10 = load ptr, ptr %4, align 8, !dbg !33, !nonnull !14, !align !18
  store i32 1, ptr %10, align 4, !dbg !35
  store i32 10, ptr %3, align 4, !dbg !36
  br label %13, !dbg !36

11:                                               ; preds = %2
  %12 = load ptr, ptr %4, align 8, !dbg !37, !nonnull !14, !align !18
  store i32 2, ptr %12, align 4, !dbg !38
  store i32 20, ptr %3, align 4, !dbg !39
  br label %13, !dbg !39

13:                                               ; preds = %11, %9
  %14 = load i32, ptr %3, align 4, !dbg !40
  ret i32 %14, !dbg !40
}

; Function Attrs: mustprogress noinline nounwind sspstrong uwtable
define dso_local noundef i32 @_Z15references_demov() #0 !dbg !41 {
  %1 = alloca i32, align 4
  %2 = alloca i32, align 4
  %3 = alloca i32, align 4
    #dbg_declare(ptr %1, !44, !DIExpression(), !45)
  store i32 5, ptr %1, align 4, !dbg !45
  call void @_Z4incrRi(ptr noundef nonnull align 4 dereferenceable(4) %1), !dbg !46
    #dbg_declare(ptr %2, !47, !DIExpression(), !48)
  store i32 0, ptr %2, align 4, !dbg !48
    #dbg_declare(ptr %3, !49, !DIExpression(), !50)
  %4 = call noundef i32 @_Z12multi_returnRib_XCORRUPT(ptr noundef nonnull align 4 dereferenceable(4) %2, i1 noundef zeroext true), !dbg !51
  store i32 %4, ptr %3, align 4, !dbg !50
  %5 = load i32, ptr %1, align 4, !dbg !52
  %6 = load i32, ptr %2, align 4, !dbg !53
  %7 = add nsw i32 %5, %6, !dbg !54
  %8 = load i32, ptr %3, align 4, !dbg !55
  %9 = add nsw i32 %7, %8, !dbg !56
  ret i32 %9, !dbg !57
}

attributes #0 = { mustprogress noinline nounwind sspstrong uwtable "frame-pointer"="all" "min-legal-vector-width"="0" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "target-cpu"="x86-64" "target-features"="+cmov,+cx8,+fxsr,+mmx,+sse,+sse2,+x87" "tune-cpu"="generic" }

!llvm.dbg.cu = !{!0}
!llvm.module.flags = !{!2, !3, !4, !5, !6, !7}
!llvm.ident = !{!8}

!0 = distinct !DICompileUnit(language: DW_LANG_C_plus_plus_14, file: !1, producer: "clang version 23.1.5", isOptimized: false, runtimeVersion: 0, emissionKind: FullDebug, splitDebugInlining: false, nameTableKind: None)
!1 = !DIFile(filename: "tests/ir_lowering/references_exclusive.cpp", directory: "/home/anishogale/loom", checksumkind: CSK_MD5, checksum: "927ce1795d3bffd10fb5a3f62ae58f5b")
!2 = !{i32 7, !"Dwarf Version", i32 5}
!3 = !{i32 2, !"Debug Info Version", i32 3}
!4 = !{i32 8, !"PIC Level", i32 2}
!5 = !{i32 7, !"PIE Level", i32 2}
!6 = !{i32 7, !"uwtable", i32 2}
!7 = !{i32 7, !"frame-pointer", i32 2}
!8 = !{!"clang version 23.1.5"}
!9 = distinct !DISubprogram(name: "incr", linkageName: "_Z4incrRi", scope: !1, file: !1, line: 8, type: !10, scopeLine: 8, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, retainedNodes: !14)
!10 = !DISubroutineType(types: !11)
!11 = !{null, !12}
!12 = !DIDerivedType(tag: DW_TAG_reference_type, baseType: !13, size: 64)
!13 = !DIBasicType(name: "int", size: 32, encoding: DW_ATE_signed)
!14 = !{}
!15 = !DILocalVariable(name: "x", arg: 1, scope: !9, file: !1, line: 8, type: !12)
!16 = !DILocation(line: 8, column: 16, scope: !9)
!17 = !DILocation(line: 9, column: 7, scope: !9)
!18 = !{i64 4}
!19 = !DILocation(line: 9, column: 9, scope: !9)
!20 = !DILocation(line: 9, column: 3, scope: !9)
!21 = !DILocation(line: 9, column: 5, scope: !9)
!22 = !DILocation(line: 10, column: 1, scope: !9)
!23 = distinct !DISubprogram(name: "multi_return", linkageName: "_Z12multi_returnRib", scope: !1, file: !1, line: 12, type: !24, scopeLine: 12, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, retainedNodes: !14)
!24 = !DISubroutineType(types: !25)
!25 = !{!13, !12, !26}
!26 = !DIBasicType(name: "bool", size: 8, encoding: DW_ATE_boolean)
!27 = !DILocalVariable(name: "out", arg: 1, scope: !23, file: !1, line: 12, type: !12)
!28 = !DILocation(line: 12, column: 23, scope: !23)
!29 = !DILocalVariable(name: "c", arg: 2, scope: !23, file: !1, line: 12, type: !26)
!30 = !DILocation(line: 12, column: 33, scope: !23)
!31 = !DILocation(line: 13, column: 7, scope: !32)
!32 = distinct !DILexicalBlock(scope: !23, file: !1, line: 13, column: 7)
!33 = !DILocation(line: 14, column: 5, scope: !34)
!34 = distinct !DILexicalBlock(scope: !32, file: !1, line: 13, column: 10)
!35 = !DILocation(line: 14, column: 9, scope: !34)
!36 = !DILocation(line: 15, column: 5, scope: !34)
!37 = !DILocation(line: 17, column: 3, scope: !23)
!38 = !DILocation(line: 17, column: 7, scope: !23)
!39 = !DILocation(line: 18, column: 3, scope: !23)
!40 = !DILocation(line: 19, column: 1, scope: !23)
!41 = distinct !DISubprogram(name: "references_demo", linkageName: "_Z15references_demov", scope: !1, file: !1, line: 21, type: !42, scopeLine: 21, flags: DIFlagPrototyped, spFlags: DISPFlagDefinition, unit: !0, retainedNodes: !14)
!42 = !DISubroutineType(types: !43)
!43 = !{!13}
!44 = !DILocalVariable(name: "v", scope: !41, file: !1, line: 22, type: !13)
!45 = !DILocation(line: 22, column: 7, scope: !41)
!46 = !DILocation(line: 23, column: 3, scope: !41)
!47 = !DILocalVariable(name: "w", scope: !41, file: !1, line: 25, type: !13)
!48 = !DILocation(line: 25, column: 7, scope: !41)
!49 = !DILocalVariable(name: "r", scope: !41, file: !1, line: 26, type: !13)
!50 = !DILocation(line: 26, column: 7, scope: !41)
!51 = !DILocation(line: 26, column: 11, scope: !41)
!52 = !DILocation(line: 28, column: 10, scope: !41)
!53 = !DILocation(line: 28, column: 14, scope: !41)
!54 = !DILocation(line: 28, column: 12, scope: !41)
!55 = !DILocation(line: 28, column: 18, scope: !41)
!56 = !DILocation(line: 28, column: 16, scope: !41)
!57 = !DILocation(line: 28, column: 3, scope: !41)
