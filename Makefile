CC = gcc
CFLAGS = -std=c11 -O2 -Wall -Wextra
TEST_BINS = hello_vos core_features_vos smoke_abs_vos smoke_power_vos smoke_switch_vos operators_control_vos classes_arrays_vos inheritance_overloads_vos input_vos input_statement_vos input_auto_vos dynamic_input_arithmetic_vos interpolation_conversion_vos

.PHONY: boot test clean

boot:
	$(CC) $(CFLAGS) boot/main.c -o boot/vosc_boot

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
	run_test tests/hello.vos hello_vos 42 'Hello World from VOS Language!'; \
	run_test tests/core_features.vos core_features_vos 8 'switch eight\ncore features'; \
	run_test tests/smoke_abs.vos smoke_abs_vos 15 ''; \
	run_test tests/smoke_power.vos smoke_power_vos 8 ''; \
	run_test tests/smoke_switch.vos smoke_switch_vos 42 'eight'; \
	run_test tests/operators_control.vos operators_control_vos 42 'operators and control flow pass'; \
	run_test tests/classes_arrays.vos classes_arrays_vos 42 'counter dtor\ncounter dtor\nclass and object arrays pass\ncounter dtor\ncounter dtor\ncounter dtor'; \
	run_test tests/inheritance_overloads.vos inheritance_overloads_vos 42 'inheritance and overloads pass\nderived-only dtor\nderived dtor\nbase dtor\nderived dtor\nbase dtor'; \
	./boot/vosc_boot tests/input.vos -o input_vos; \
	set +e; printf '37\n' | ./input_vos; code=$$?; set -e; \
	printf 'tests/input.vos: exit %s\n' "$$code"; test "$$code" -eq 37; \
	set +e; printf '%s\n' '-12' | ./input_vos; code=$$?; set -e; test "$$code" -eq 244; \
	set +e; printf '%s\n' '+9' | ./input_vos; code=$$?; set -e; test "$$code" -eq 9; \
	set +e; ./input_vos </dev/null; code=$$?; set -e; test "$$code" -eq 0; \
	./boot/vosc_boot tests/input_statement.vos -o input_statement_vos; \
	set +e; printf '123\n' | ./input_statement_vos; code=$$?; set -e; test "$$code" -eq 0; \
	./boot/vosc_boot tests/input_auto.vos -o input_auto_vos; \
	set +e; printf '37\n' | ./input_auto_vos > /tmp/vos_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: 37\nnext: 38\n' | cmp - /tmp/vos_input_auto.out; \
	set +e; printf '0037\n' | ./input_auto_vos > /tmp/vos_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: 37\nnext: 38\n' | cmp - /tmp/vos_input_auto.out; \
	set +e; printf 'hello\n' | ./input_auto_vos > /tmp/vos_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: hello\nnext: 1\n' | cmp - /tmp/vos_input_auto.out; \
	set +e; printf '12abc\n' | ./input_auto_vos > /tmp/vos_input_auto.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'You entered: 12abc\nnext: 13\n' | cmp - /tmp/vos_input_auto.out; \
	rm -f /tmp/vos_input_auto.out; \
	./boot/vosc_boot tests/dynamic_input_arithmetic.vos -o dynamic_input_arithmetic_vos; \
	set +e; printf '7\n' | ./dynamic_input_arithmetic_vos > /tmp/vos_dynamic_arithmetic.out; code=$$?; set -e; \
	test "$$code" -eq 0; printf 'multiply: 49\nplus: 9\nsubtract: 5\ndivide: 3\nremainder: 1\npower: 49\nbitwise: 3\nbitwise or: 15\nbitwise xor: 4\nleft shift: 14\nright shift: 3\nequal: true\nnot equal: true\nless: true\nless or equal: true\ngreater: true\ngreater or equal: true\nlogical and: true\nlogical or: true\nshort circuit: false\nparentheses: 48\nnested parentheses: 15\nlogical not: false\nbitwise not: -8\nabsolute: 7\n' | cmp - /tmp/vos_dynamic_arithmetic.out; \
	rm -f /tmp/vos_dynamic_arithmetic.out; \
	./boot/vosc_boot tests/interpolation_conversion.vos -o interpolation_conversion_vos; \
	set +e; output=$$(./interpolation_conversion_vos); code=$$?; set -e; \
	printf '%s: exit %s\n' 'tests/interpolation_conversion.vos' "$$code"; \
	test "$$code" -eq 42; \
	test "$$output" = "$$(printf 'a: 42, active: true, empty: false\nsum expression: 43\nexplicit string conversion: 42\nstring value: ready\n')"; \
	run_reject tests/private_access_rejected.vos "field 'hidden' is not accessible"; \
	run_reject tests/private_method_rejected.vos "method 'hidden' is not accessible"; \
	run_reject tests/protected_method_rejected.vos "method 'hidden' is not accessible"; \
	run_reject tests/protected_access_rejected.vos "field 'value' is not accessible"; \
	run_reject tests/nested_struct_access_rejected.vos "field 'hidden' is not accessible"; \
	run_reject tests/ambiguous_overload_rejected.vos "ambiguous overload"

clean:
	rm -f boot/vosc_boot $(TEST_BINS)