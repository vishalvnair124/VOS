CC = gcc
CFLAGS = -std=c11 -O2 -Wall -Wextra
TEST_BINS = hello_vosl core_features_vosl smoke_abs_vosl smoke_power_vosl smoke_switch_vosl operators_control_vosl classes_arrays_vosl inheritance_overloads_vosl inheritance_hierarchical_multilevel_vosl inheritance_interfaces_vosl matrices_tables_vosl input_vosl input_statement_vosl input_auto_vosl dynamic_input_arithmetic_vosl interpolation_conversion_vosl static_feature_vosl dynamic_collections_vosl enums_vosl modules_import_vosl division_by_zero_vosl type_compatibility_vosl

.PHONY: boot test clean

boot:
	$(CC) $(CFLAGS) boot/main.c boot/arena.c boot/lexer.c boot/parser.c boot/sema.c boot/emit_x64.c -o boot/vosc_boot

test: boot
	@set -eu; \
	run_test() { \
		source="$$1"; binary="$$2"; expected_code="$$3"; expected_output=$$(printf '%b' "$$4"); \
		./boot/vosc_boot "$$source" -o "$$binary"; \
		set +e; output=$$("./$$binary"); code=$$?; set -e; \
		printf '%s: exit %s\n' "$$source" "$$code"; \
		test "$$code" -eq "$$expected_code"; \
		test "$$output" = "$$expected_output"; \
	}; \
	run_reject() { \
		source="$$1"; expected="$$2"; \
		set +e; diagnostic=$$(./boot/vosc_boot "$$source" -o /tmp/vos_rejected 2>&1); code=$$?; set -e; \
		test "$$code" -ne 0; \
		printf '%s: rejected as expected\n' "$$source"; \
		printf '%s\n' "$$diagnostic" | grep -q "$$expected"; \
	}; \
	run_runtime_error() { \
		source="$$1"; binary="$$2"; input="$$3"; expected="$$4"; \
		./boot/vosc_boot "$$source" -o "$$binary"; \
		set +e; output=$$(printf '%s\n' "$$input" | "./$$binary" 2>&1); code=$$?; set -e; \
		test "$$code" -eq 1; \
		test "$$output" = "$$expected"; \
		printf '%s: runtime error reported as expected\n' "$$source ($$input)"; \
	}; \
	run_test tests/hello.vosl hello_vosl 42 'Hello World from VOS Language!'; \
	run_test tests/core_features.vosl core_features_vosl 8 'switch eight\ncore features'; \
	run_test tests/smoke_abs.vosl smoke_abs_vosl 15 ''; \
	run_test tests/smoke_power.vosl smoke_power_vosl 8 ''; \
	run_test tests/smoke_switch.vosl smoke_switch_vosl 42 'eight'; \
	run_test tests/operators_control.vosl operators_control_vosl 42 'operators and control flow pass'; \
	run_test tests/classes_arrays.vosl classes_arrays_vosl 42 'counter dtor\ncounter dtor\nclass and object arrays pass\ncounter dtor\ncounter dtor\ncounter dtor'; \
	run_test tests/inheritance_overloads.vosl inheritance_overloads_vosl 42 'inheritance and overloads pass\nderived-only dtor\nderived dtor\nbase dtor\nderived dtor\nbase dtor'; \
	run_test tests/inheritance_hierarchical_multilevel.vosl inheritance_hierarchical_multilevel_vosl 42 'hierarchical and multilevel inheritance pass'; \
	run_test tests/inheritance_interfaces.vosl inheritance_interfaces_vosl 42 'entity\nentity\nentity\nentity'; \
	run_test tests/matrices_tables.vosl matrices_tables_vosl 42 'Ana: 20, Bo: 31'; \
	./boot/vosc_boot tests/input.vosl -o input_vosl; \
	set +e; printf '37\n' | ./input_vosl; code=$$?; set -e; \
	printf 'tests/input.vosl: exit %s\n' "$$code"; test "$$code" -eq 37; \
	set +e; printf '%s\n' '-12' | ./input_vosl; code=$$?; set -e; test "$$code" -eq 244; \
	set +e; printf '%s\n' '+9' | ./input_vosl; code=$$?; set -e; test "$$code" -eq 9; \
	set +e; ./input_vosl </dev/null; code=$$?; set -e; test "$$code" -eq 0; \
	./boot/vosc_boot tests/input_statement.vosl -o input_statement_vosl; \
	set +e; printf '123\n' | ./input_statement_vosl; code=$$?; set -e; test "$$code" -eq 0; \
	./boot/vosc_boot tests/input_auto.vosl -o input_auto_vosl; \
	set +e; printf '37\n' | ./input_auto_vosl > /tmp/vosl_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: 37\nnext: 38\n' | cmp - /tmp/vosl_input_auto.out; \
	set +e; printf '0037\n' | ./input_auto_vosl > /tmp/vosl_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: 37\nnext: 38\n' | cmp - /tmp/vosl_input_auto.out; \
	set +e; printf 'hello\n' | ./input_auto_vosl > /tmp/vosl_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: hello\nnext: 1\n' | cmp - /tmp/vosl_input_auto.out; \
	set +e; printf '12abc\n' | ./input_auto_vosl > /tmp/vosl_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: 12abc\nnext: 13\n' | cmp - /tmp/vosl_input_auto.out; \
	rm -f /tmp/vosl_input_auto.out; \
	./boot/vosc_boot tests/dynamic_input_arithmetic.vosl -o dynamic_input_arithmetic_vosl; \
	set +e; printf '7\n' | ./dynamic_input_arithmetic_vosl > /tmp/vosl_dynamic_arithmetic.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'multiply: 49\nplus: 9\nsubtract: 5\ndivide: 3\nremainder: 1\npower: 49\nbitwise: 3\nbitwise or: 15\nbitwise xor: 4\nleft shift: 14\nright shift: 3\nequal: true\nnot equal: true\nless: true\nless or equal: true\ngreater: true\ngreater or equal: true\nlogical and: true\nlogical or: true\nshort circuit: false\nparentheses: 48\nnested parentheses: 15\nlogical not: false\nbitwise not: -8\nabsolute: 7\n' | cmp - /tmp/vosl_dynamic_arithmetic.out; \
	rm -f /tmp/vosl_dynamic_arithmetic.out; \
	./boot/vosc_boot tests/interpolation_conversion.vosl -o interpolation_conversion_vosl; \
	set +e; output=$$(./interpolation_conversion_vosl); code=$$?; set -e; \
	printf '%s: exit %s\n' 'tests/interpolation_conversion.vosl' "$$code"; \
	test "$$code" -eq 42; \
	test "$$output" = "$$(printf 'a: 42, active: true, empty: false\nsum expression: 43\nexplicit string conversion: 42\nstring value: ready\n')"; \
	run_test tests/static_feature.vosl static_feature_vosl 42 'static class feature pass\n'; \
	run_test tests/dynamic_collections.vosl dynamic_collections_vosl 42 'dynamic collections pass\n'; \
	run_test tests/enums.vosl enums_vosl 42 'enum pass'; \
	run_test tests/modules_import.vosl modules_import_vosl 42 ''; \
	run_test tests/type_compatibility.vosl type_compatibility_vosl 42 ''; \
	run_runtime_error tests/division_by_zero.vosl division_by_zero_vosl 0 'Runtime error: division or modulo by zero'; \
	run_runtime_error tests/division_by_zero.vosl division_by_zero_vosl 1 'Runtime error: division or modulo by zero'; \
	run_runtime_error tests/division_by_zero.vosl division_by_zero_vosl 2 'Runtime error: division or modulo by zero'; \
	run_runtime_error tests/division_by_zero.vosl division_by_zero_vosl 3 'Runtime error: division or modulo by zero'; \
	run_reject tests/private_access_rejected.vosl "field 'hidden' is not accessible"; \
	run_reject tests/private_method_rejected.vosl "method 'hidden' is not accessible"; \
	run_reject tests/protected_method_rejected.vosl "method 'hidden' is not accessible"; \
	run_reject tests/protected_access_rejected.vosl "field 'value' is not accessible"; \
	run_reject tests/nested_struct_access_rejected.vosl "field 'hidden' is not accessible"; \
	run_reject tests/ambiguous_overload_rejected.vosl "ambiguous overload"; \
	run_reject tests/static_object_rejected.vosl "static field 'value' must be accessed through its class"; \
	run_reject tests/interface_missing_method_rejected.vosl "must provide public method"; \
	run_reject tests/enum_unknown_member_rejected.vosl "has no member"; \
	run_reject tests/module_unimported_symbol_rejected.vosl "no matching function overload"; \
	run_reject tests/module_missing_symbol_rejected.vosl "has no function"; \
	run_reject tests/type_mismatch_initializer_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_assignment_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_field_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_return_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_default_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_argument_rejected.vosl "no matching function overload"; \
	run_reject tests/type_mismatch_static_field_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_table_rejected.vosl "type does not match column"; \
	run_reject tests/type_mismatch_bool_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_double_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_string_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_unsigned_rejected.vosl "type mismatch"; \
	run_reject tests/integer_range_rejected.vosl "type mismatch"; \
	run_reject tests/integer_width_mismatch_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_class_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_enum_rejected.vosl "type mismatch"; \
	run_reject tests/type_mismatch_collection_rejected.vosl "type mismatch"; \
	run_reject tests/matrix_element_mismatch_rejected.vosl "matrix assignment requires matching element types"; \
	run_reject tests/array_reassignment_rejected.vosl "array reassignment is not supported"; \
	run_reject tests/unknown_type_rejected.vosl "unknown variable type"; \
	run_reject tests/invalid_string_arithmetic_rejected.vosl "operator does not support operand types"; \
	run_reject tests/invalid_string_condition_rejected.vosl "condition must be boolean or integer"; \
	run_reject tests/unsupported_double_arithmetic_rejected.vosl "scalar double arithmetic is not supported"; \
	run_reject tests/instance_field_initializer_rejected.vosl "instance field initializers are not supported"

clean:
	rm -f boot/vosc_boot $(TEST_BINS)