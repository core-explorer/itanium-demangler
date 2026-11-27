#include "FormatDemangle.hxx"
#include "Base36.hxx"
#include "CompositeStack.hxx"
#include "DemangleBasicType.hxx"
#include "DemanglingDialect.hxx"
#include "FormatMangle.hxx"
#include "FunctionClassification.hxx"
#include "HighlightedText.hxx"
#include "LengthOnly.hxx"
#include "ParseName.hxx"
#include "ParseResult.hxx"
#include "ProductionType.hxx"
#include "RelativeDemangle.hxx"
#include "ResolveSubstitution.hxx"
#include "../util/Decoration.hxx"
#include "../util/split.hxx"
#include "../util/string.hxx"
#include <cstring>

namespace swartalf::itanium {
using enum ProductionType;
using namespace std::string_literals;
using namespace std::string_view_literals;

std::optional<int> get_pack_size(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, RecursionLimit max_recursion) {
	if (max_recursion == 0) {
		return std::nullopt;
	}
	--max_recursion;
	if (res.type == template_param) {
		const auto* tr = resolve_template_param(res, tp);
		if (not tr) {
			return std::nullopt;
		}
		const auto* pk = std::get_if<ParseResult>(tr->comps.data());
		if (not pk or pk->type != template_arg_pack) {
			return std::nullopt;
		}
		int count = 0;
		for (const auto& c : pk->comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				count++;
			}
		}
		return count;
	}

	if (res.type == substitution) {
		auto [sr, new_subs, stp] = resolve_substitution(res, subs);
		if (not sr) {
			return std::nullopt;
		}
		return get_pack_size(*sr, new_subs, *stp, max_recursion);
	}

	for (const auto& c : res.comps) {
		if (const auto* p = std::get_if<ParseResult>(&c); p) {
			auto op = get_pack_size(*p, subs, tp, max_recursion);
			if (op) {
				return op;
			}
		}
	}
	return std::nullopt;
}

struct PackSelector {
	using value_type = int;
	static constexpr value_type all = -1;
	value_type val = all;
};
template <typename Formatter>
std::expected<typename Formatter::value_type, ParseError> format_demangled(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion);

namespace {

std::string make_error() {
	return "_ERROR"s;
}

template <ProductionType ltype>
struct FormatDemangle {
private:
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult&, const SubstitutionTableView&, const NestedTemplateParams&, const DemanglingDialect&, Formatter&, Stacked<typename Formatter::value_type>&, PackSelector, const SkipSpec&, RecursionLimit) {
		using StringType = Formatter::value_type;
		return StringType(make_error());
	}

	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult&, const SubstitutionTableView&, const NestedTemplateParams&, const DemanglingDialect&, Formatter&, PackSelector, const SkipSpec&, RecursionLimit) {
		using StringType = Formatter::value_type;
		return StringType(make_error());
	}
};

template <ProductionType ltype, typename Formatter>
auto format_demangled_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion);

template <ProductionType ltype, typename Formatter>
auto format_demangledp(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion);

template <>
struct FormatDemangle<class_enum_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		(void)stack;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto result = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				return result;
			}
		}

		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<extended_qualifier> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;
		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				if (not p) {
					p = x;
				} else {
					q = x;
					break;
				}
			}
		}
		using StringType = typename Formatter::value_type;
		if (not p or not q) {
			return StringType(make_error());
		}
		auto tmp = compose(format_demangled_type(*q, subs, tp, dv, formatter, stack, ps, skip, max_recursion));
		if (not tmp) {
			return tmp;
		}
		*tmp += " ";
		auto tmp2 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not tmp2) {
			return tmp2;
		}
		*tmp += *tmp2;
		return tmp;
	}
};

template <>
struct FormatDemangle<pointer_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				stack.append(Decoration::pointer, formatter, "*");
				auto result = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not result) {
					return result;
				}
				auto [text, mod, invalid] = stack.pop();
				if (not invalid) {
					result->head += text;
				}

				return result;
			}
		}

		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<restrict_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using namespace std::string_view_literals;
		using StringType = typename Formatter::value_type;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = StringType(" "sv);
				switch (dv.restrict_keyword) {
				case RestrictKeyword::no_underscore:
					tmp += formatter.decorate(Decoration::const_keyword, "restrict");
					break;
				case RestrictKeyword::one_underscore:
					tmp += formatter.decorate(Decoration::const_keyword, "__restrict");
					break;
				case RestrictKeyword::two_underscore:
					tmp += formatter.decorate(Decoration::const_keyword, "__restrict__");
					break;
				}

				stack.stack.emplace_back(std::move(tmp), StackModifierType::restrict_);
				auto result = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not result) {
					return result;
				}
				auto [text, mod, invalid] = stack.pop();
				if (not invalid) {
					result->head += text;
				}

				return result;
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<pack_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		auto cstack = stack;

		if (not dv.resolve_template_args or not dv.resolve_packs) {
			for (const auto& c : res.comps) {
				if (const auto* p = std::get_if<ParseResult>(&c); p) {
					auto tmp = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					return *tmp + "...";
				}
			}
		}

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto ops = get_pack_size(*p, subs, tp, max_recursion);
				if (not ops) {
					auto tmp = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					return *tmp + "...";
				}

				if (*ops == 0) {
					return {};
				}

				StringType result;

				for (int i = 0; i < *ops; ++i) {
					Stacked<StringType> pstack = cstack;
					PackSelector pi {i};
					if (ps.val != PackSelector::all and ps.val != pi.val) {
						continue;
					}
					auto tmp = format_demangled_type(*p, subs, tp, dv, formatter, pstack, pi, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					if (tmp->empty()) {
						continue;
					}
					if (not result.empty()) {
						result += ", ";
					}
					result += *compose(tmp);
					for (size_t j = 0; j < stack.stack.size(); j++) {
						stack.stack[j].invalidated |= pstack.stack[j].invalidated;
					}
				}

				return result;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<pointer_to_member_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;
		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				if (not p) {
					p = x;
				} else {
					q = x;
					break;
				}
			}
		}
		if (not p or not q) {
			return StringType(make_error());
		}

		Stacked<StringType> pstack;
		auto cn = format_demangled_type(*p, subs, tp, dv, formatter, pstack, ps, skip, max_recursion);
		if (not cn) {
			return cn;
		}

		stack.append(compose(*cn) + formatter.decorate(Decoration::noise, "::") + formatter.decorate(Decoration::pointer, "*"), StackModifierType::pointer);
		auto result = format_demangled_type(*q, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
		if (not result) {
			return result;
		}
		auto [text, mod, invalid] = stack.pop();
		if (not invalid) {
			result->head += " ";
			result->head += text;
		}

		return result;
	}
};

template <>
struct FormatDemangle<reference_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				bool invalidate = false;

				for (auto& [t, m, i] : stack.stack) {
					if (m == StackModifierType::rval_ref) {
						i = true;
					}
					if (m == StackModifierType::ref) {
						invalidate = true;
					}
				}

				if (not invalidate) {
					stack.append(Decoration::reference, formatter, formatter.escape("&"));
				}

				auto result = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not result) {
					return result;
				}

				if (not invalidate) {
					auto [text, mod, invalid] = stack.pop();
					if (not invalid) {
						result->head += text;
					}
				}

				return result;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<rvalue_reference_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				bool invalidate = false;
				for (const auto& [t, m, i] : stack.stack) {
					if (m == StackModifierType::ref or m == StackModifierType::rval_ref) {
						invalidate = true;
					}
				}
				if (not invalidate) {
					stack.append(Decoration::rvalue_reference, formatter, formatter.escape("&&"));
				}

				auto result = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not result) {
					return result;
				}
				if (not invalidate) {
					auto [text, mod, invalid] = stack.pop();
					if (not result->empty() and not invalid) {
						result->head += text;
					}
				}
				return result;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<array_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const ParseResult* xtype = nullptr;
		const ParseResult* ysize = nullptr;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (not xtype) {
					xtype = p;
				} else {
					ysize = xtype;
					xtype = p;
					break;
				}
			}
		}

		if (xtype) {
			auto entry_depth = stack.stack.size();
			auto ttmp = format_demangled_type(*xtype, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
			if (not ttmp) {
				return ttmp;
			}
			auto& tmp = *ttmp;

			if (not stack.empty() and stack.stack.back().mod == StackModifierType::const_ and not stack.stack.back().invalidated) {
				tmp.head += ' ';
				tmp.head += stack.stack.back().text;
				stack.stack.back().invalidated = true;
			}

			auto partial = stack.partial_collapse(entry_depth);

			CompositeStack<StringType> result;
			result.head = tmp.head;
			if (not partial.empty()) {
				result.head += " (" + partial;
				result.tail = ") ";
			} else {
				result.head += ' ';
			}

			if (ysize) {
				result.tail += formatter.decorate(Decoration::array_brackets, "[");
				auto tmp2 = format_demangled(*ysize, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp2) {
					return tmp2;
				}
				result.tail += *tmp2;
				result.tail += formatter.decorate(Decoration::array_brackets, "]");
			} else {
				result.tail += formatter.decorate(Decoration::array_brackets, "[]");
			}

			result.tail += tmp.tail;
			return result;
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<vector_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const ParseResult* xtype = nullptr;
		const ParseResult* ysize = nullptr;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (not xtype) {
					xtype = p;
				} else {
					ysize = xtype;
					xtype = p;
					break;
				}
			}
		}
		if (not xtype or not ysize) {
			return StringType(make_error());
		}

		auto result = compose(format_demangled_type(*xtype, subs, tp, dv, formatter, stack, ps, skip, max_recursion));
		if (not result) {
			return result;
		}

		*result += ' ';

		if (dv.compiler_dialect == CompilerDialect::gcc) {
			*result += formatter.decorate(Decoration::array_brackets, "__vector(");
		} else {
			*result += formatter.decorate(Decoration::array_brackets, "vector[");
		}

		auto tmp = format_demangled(*ysize, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not tmp) {
			return tmp;
		}
		*result += *tmp;
		if (dv.compiler_dialect == CompilerDialect::gcc) {
			*result += formatter.decorate(Decoration::array_brackets, ")");
		} else {
			*result += formatter.decorate(Decoration::array_brackets, "]");
		}

		return result;
	}
};

template <typename Formatter>
std::expected<typename Formatter::value_type, ParseError> format_function_parameters(std::span<const std::variant<std::string_view, ParseResult>> comps, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, unsigned previous_params, bool explicit_object_param, RecursionLimit max_recursion) {
	using StringType = typename Formatter::value_type;

	if (comps.size() == 1) {
		const auto* x = std::get_if<ParseResult>(comps.data());
		if (x and x->type == type and x->comps.size() == 1) {
			const auto* y = std::get_if<ParseResult>(x->comps.data());
			if (y and y->type == builtin_type and y->comps.size() == 1) {
				const auto* z = std::get_if<ParseResult>(y->comps.data());
				if (z and z->type == builtin_other_type) {
					const auto* l = std::get_if<std::string_view>(z->comps.data());
					if (l and *l == "v") {
						return StringType {};
					}
				}
			}
		}
	}

	StringType params;
	bool first = previous_params == 0;
	size_t pcount = previous_params;
	for (const auto& cq : comps) {
		const auto* x = std::get_if<ParseResult>(&cq);
		if (x) {
			if (x->type == type and x->comps.size() == 1) {
				const auto* y = std::get_if<ParseResult>(x->comps.data());
				if (y) {
					x = y;
				}
			}

			Stacked<StringType> pstack;
			if (x->type == pack_type and x->comps.size() == 2) {
				auto ops = get_pack_size(*x, subs, tp, max_recursion);
				const auto* pack_exp = std::get_if<ParseResult>(&x->comps[1]);
				if (ops and pack_exp) {
					int pack_size = *ops;
					for (int i = 0; i < pack_size; ++i) {
						PackSelector psi {i};
						auto ctmp = compose(format_demangled_type(*pack_exp, subs, tp, dv, formatter, pstack, psi, skip, max_recursion));

						auto& tmp = *ctmp;
						if (tmp.empty()) {
							continue;
						}

						if (first) {
							first = false;
							if (explicit_object_param) {
								params += formatter.decorate(Decoration::keyword, "this");
								params += ' ';
							}
						} else {
							params += ", ";
						}

						if (pcount >= dv.max_function_parameters) {
							params += ".";
							break;
						}

						if (pcount & 1) {
							params += formatter.decorate(Decoration::call_parameter_odd, tmp);
						} else {
							params += formatter.decorate(Decoration::call_parameter_even, tmp);
						}
						pcount++;
					}
					continue;
				}
			}

			auto ctmp = compose(format_demangled_type(*x, subs, tp, dv, formatter, pstack, ps, skip, max_recursion));
			if (not ctmp) {
				return ctmp;
			}
			auto& tmp = *ctmp;
			if (tmp.empty()) {
				continue;
			}

			if (first) {
				first = false;
				if (explicit_object_param) {
					params += formatter.decorate(Decoration::keyword, "this");
					params += ' ';
				}
			} else {
				params += ", ";
			}

			if (pcount >= dv.max_function_parameters) {
				params += ".";
				break;
			}

			if (pcount & 1) {
				params += formatter.decorate(Decoration::call_parameter_odd, tmp);
			} else {
				params += formatter.decorate(Decoration::call_parameter_even, tmp);
			}
			pcount++;
		}
	}

	return params;
}

template <typename Formatter>
std::expected<typename Formatter::value_type, ParseError> format_function_parameters(const ParseResult& q, const SubstitutionTableView& subs, const NestedTemplateParams& ntt, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, bool had_return, unsigned previous_params, bool explicit_object_param, RecursionLimit max_recursion) {
	auto comps = std::span<const std::variant<std::string_view, ParseResult>>(q.comps);
	auto rcomps = comps.subspan(not had_return);

	return format_function_parameters(rcomps, subs, ntt, dv, formatter, ps, skip, previous_params, explicit_object_param, max_recursion);
}

template <>
struct FormatDemangle<function_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		(void)stack;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		if (not dv.resolve_function_signatures) {
			return StringType(formatter.decorate(Decoration::generic_italic, "F"));
		}

		const ParseResult* q = nullptr;
		const ParseResult* qdo = nullptr;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x and x->type == bare_function_type) {
				q = x;
			}
			if (x and x->type == exception_spec) {
				qdo = x;
			}
		}
		if (not q) {
			return std::unexpected(ParseError::mismatched_literal);
		}
		CompositeStack<StringType> ret;
		auto entry_depth = stack.stack.size();
		for (const auto& cq : q->comps) {
			const auto* x = std::get_if<ParseResult>(&cq);
			if (x) {
				auto tmp = format_demangled_type(*x, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not tmp) {
					return std::unexpected(tmp.error());
				}
				ret = *tmp;

				break;
			}
		}

		StringType pparams;
		pparams += formatter.decorate(Decoration::call_parentheses, "(");
		unsigned previous_params = 0;
		auto params = format_function_parameters(*q, subs, tp, dv, formatter, ps, skip, false, previous_params, false, max_recursion);
		if (not params) {
			return params;
		}

		pparams += *params;
		pparams += formatter.decorate(Decoration::call_parentheses, ")");

		if (qdo) {
			pparams += ' ';
			auto tmp = format_demangled(*qdo, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp) {
				return std::unexpected(tmp.error());
			}
			pparams += *tmp;
		}

		auto partial = stack.partial_collapse(entry_depth);

		CompositeStack<StringType> result;
		result.head = ret.head;
		if (not partial.empty()) {
			result.head += " (" + partial;
			result.tail = ")";
		} else {
			result.head += ' ';
		}

		result.tail += pparams;
		result.tail += ret.tail;

		return result;
	}
};

template <>
struct FormatDemangle<const_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				stack.append(Decoration::const_keyword, formatter, "const");
				auto result = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not result) {
					return result;
				}

				auto mod = stack.pop();
				if (not mod.invalidated) {
					result->head += " ";
					result->head += mod.text;
				}

				return result;
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<decltype_> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>&, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				std::string s = dv.compiler_dialect == CompilerDialect::gcc ? " "s : ""s;
				auto tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return std::unexpected(tmp.error());
				}
				return formatter.decorate(Decoration::keyword, "decltype") + s + "(" + *tmp + ")";
			}
		}
		using StringType = typename Formatter::value_type;
		return expand(StringType(make_error()));
	}
};

template <>
struct FormatDemangle<complex_type_c99> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				auto tmp = format_demangled_type(*x, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}

				auto kw = "_Complex"sv;
				if (dv.complex_keyword == ComplexKeyword::no_underscore) {
					kw = "complex"sv;
				} else if (dv.complex_keyword == ComplexKeyword::two_underscore) {
					kw = "__complex__"sv;
				}
				if (dv.complex_orientation == ComplexOrientation::east_complex) {
					return compose(*tmp) + " " + formatter.decorate(Decoration::type_keyword, kw);
				}

				return formatter.decorate(Decoration::type_keyword, kw) + " " + compose(*tmp);
			}
		}
		using StringType = typename Formatter::value_type;
		return expand(StringType(make_error()));
	}
};

template <>
struct FormatDemangle<builtin_other_type> {
	template <typename Formatter>
	static typename Formatter::value_type form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>&, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)tp;
		if (const auto* p = std::get_if<std::string_view>(res.comps.data()); p) {
			return formatter.decorate(Decoration::type_keyword, demangleBasicType(*p, dv));
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<builtin_real_type> {
	template <typename Formatter>
	static typename Formatter::value_type form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>&, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)tp;
		if (const auto* p = std::get_if<std::string_view>(res.comps.data()); p) {
			return formatter.decorate(Decoration::type_keyword, demangleBasicType(*p, dv));
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<builtin_integral_type> {
	template <typename Formatter>
	static typename Formatter::value_type form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>&, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)tp;
		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (not p) {
			using StringType = typename Formatter::value_type;
			return StringType(make_error());
		}

		return formatter.decorate(Decoration::type_keyword, demangleBasicType(*p, dv));
	}
};

template <>
struct FormatDemangle<builtin_boolean_type> {
	template <typename Formatter>
	static typename Formatter::value_type form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>&, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)tp;

		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (not p) {
			using StringType = typename Formatter::value_type;
			return StringType(make_error());
		}

		return formatter.decorate(Decoration::type_keyword, demangleBasicType(*p, dv));
	}
};

template <typename Formatter>
std::optional<typename Formatter::value_type> form_simple_substitution(const std::string_view* p, const DemanglingDialect& dv, Formatter& formatter, const SkipSpec& skip, RecursionLimit max_recursion) {
	(void)max_recursion;
	using namespace std::string_view_literals;
	using StringType = typename Formatter::value_type;
	if (not p) {
		return StringType(make_error());
	}

	if (*p == "St") {
		return StringType("std"sv);
	}

	if (*p == "Sa") {
		for (const auto& a : skip.skip) {
			if (not a.demangled_parts.empty() and a.demangled_parts[0] == "std") {
				return StringType("allocator"sv);
			}
		}

		return "std" + formatter.decorate(Decoration::noise, "::") + "allocator"s;
	}
	if (*p == "Sb") {
		for (const auto& a : skip.skip) {
			if (not a.demangled_parts.empty() and a.demangled_parts[0] == "std") {
				return StringType("basic_string"sv);
			}
		}
		return "std" + formatter.decorate(Decoration::noise, "::") + "basic_string"s;
	}
	std::string sw;
	if (dv.separating_whitespace) {
		sw = " ";
	}

	for (const auto& a : skip.skip) {
		if (not a.demangled_parts.empty() and a.demangled_parts[0] == "std") {
			if (*p == "Ss") {
				if (not dv.resolve_std_typedefs) {
					return StringType("string"sv);
				}
				return formatter.escape("basic_string<char, char_traits<char>, allocator<char>" + sw + ">");
			}
			if (*p == "Si") {
				if (not dv.resolve_std_typedefs) {
					return StringType("istream"sv);
				}
				return formatter.escape("basic_istream<char, char_traits<char>" + sw + ">");
			}
			if (*p == "So") {
				if (not dv.resolve_std_typedefs) {
					return StringType("ostream"sv);
				}
				return formatter.escape("basic_ostream<char, char_traits<char>" + sw + ">");
			}
			if (*p == "Sd") {
				return formatter.escape("basic_iostream<char, char_traits<char>" + sw + ">");
			}
		}
	}

	if (*p == "Ss") {
		auto sr = formatter.decorate(Decoration::noise, "::");
		if (not dv.resolve_std_typedefs) {
			return "std" + sr + "string";
		}
		return "std" + sr + formatter.escape("basic_string<char, std") + sr + formatter.escape("char_traits<char>, std") + sr + formatter.escape("allocator<char>") + sw + formatter.escape(">");
	}
	if (*p == "Si") {
		auto sr = formatter.decorate(Decoration::noise, "::");
		if (not dv.resolve_std_typedefs) {
			return "std" + sr + "istream";
		}
		return "std" + sr + "basic_istream<char, std" + sr + "char_traits<char>" + sw + ">"s;
	}
	if (*p == "So") {
		auto sr = formatter.decorate(Decoration::noise, "::");
		if (not dv.resolve_std_typedefs) {
			return "std" + sr + "ostream";
		}
		return "std" + sr + formatter.escape("basic_ostream<char, std") + sr + formatter.escape("char_traits<char>") + sw + formatter.escape(">");
	}
	if (*p == "Sd") {
		auto sr = formatter.decorate(Decoration::noise, "::");
		if (not dv.resolve_std_typedefs) {
			return "std" + sr + "iostream";
		}
		return "std" + sr + formatter.escape("basic_iostream<char, std") + sr + formatter.escape("char_traits<char>") + sw + formatter.escape(">");
	}

	return std::nullopt;
}

template <>
struct FormatDemangle<vendor_ext_arg_type_llvm> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		(void)dv;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		if (res.comps.size() < 2) {
			return StringType(make_error());
		}

		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not p) {
					p = x;
				} else if (not q) {
					q = x;

					break;
				}
			}
		}

		if (not p or not q) {
			return StringType(make_error());
		}

		auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
		auto tmq = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not tmp) {
			return std::unexpected(tmp.error());
		}
		if (not tmq) {
			return std::unexpected(tmq.error());
		}
		auto result = "[" + *tmp + ":";
		for (const auto& c : q->comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				auto tmx = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmx) {
					return std::unexpected(tmx.error());
				}
				result += *tmx;
			}
		}

		result += "]";
		return formatter.decorate(Decoration::noise, result);
	}
};

template <>
struct FormatDemangle<substitution> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		(void)tp;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const auto* p = std::get_if<std::string_view>(res.comps.data());

		using StringType = typename Formatter::value_type;

		auto simple = form_simple_substitution(p, dv, formatter, skip, max_recursion);
		if (simple) {
			return StringType(*simple);
		}

		if ((*p == "S_" or (*p == "S" and res.comps.size() == 2 and std::holds_alternative<std::string_view>(res.comps[1]))) and not subs.entries.empty()) {
			if (not dv.resolve_substitutions) {
				return StringType(formatter.decorate(Decoration::generic_italic, "S"));
			}
			if (subs.entries[0].type == partial_nested_name) {
				return format_demangledp<partial_nested_name>(subs.entries[0], {}, subs.stp[0], dv, formatter, ps, skip, max_recursion);
			}
			return format_demangled_type(subs.entries[0], {}, subs.stp[0], dv, formatter, stack, ps, skip, max_recursion);
		}

		if (*p == "S" and res.comps.size() >= 2) {
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (q and q->type == seq_id) {
				const auto* qq = std::get_if<std::string_view>(q->comps.data());
				if (qq) {
					auto num = parseNumberBase36(*qq);
					if (num) {
						auto [val, len] = *num;
						auto idx = val + 1;
						if (idx < subs.entries.size()) {
							if (not dv.resolve_substitutions) {
								return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("S{}", *qq)));
							}
							if (subs.entries[idx].type == partial_nested_name) {
								return format_demangledp<partial_nested_name>(subs.entries[idx], subs.subspan(0, idx), subs.stp[idx], dv, formatter, ps, skip, max_recursion);
							}
							return format_demangled_type(subs.entries[idx], subs.subspan(0, idx), subs.stp[idx], dv, formatter, stack, ps, skip, max_recursion);
						}
					}
				}
			}
		}

		return StringType("S?"s);
	}

	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		(void)tp;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const auto* p = std::get_if<std::string_view>(res.comps.data());

		using StringType = typename Formatter::value_type;

		auto simple = form_simple_substitution(p, dv, formatter, skip, max_recursion);
		if (simple) {
			return StringType(*simple);
		}

		if ((*p == "S_" or (*p == "S" and res.comps.size() == 2 and std::holds_alternative<std::string_view>(res.comps[1]))) and not subs.entries.empty()) {
			if (not dv.resolve_substitutions) {
				return StringType(formatter.decorate(Decoration::generic_italic, "S"));
			}
			return format_demangled(subs.entries[0], {}, subs.stp[0], dv, formatter, ps, skip, max_recursion);
		}
		if (*p == "S" and res.comps.size() >= 2) {
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (q and q->type == seq_id) {
				const auto* qq = std::get_if<std::string_view>(q->comps.data());
				if (qq) {
					auto num = parseNumberBase36(*qq);
					if (num) {
						auto [val, len] = *num;
						auto idx = val + 1;
						if (idx < subs.entries.size()) {
							if (not dv.resolve_substitutions) {
								return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("S{}", *qq)));
							}
							return format_demangled(subs.entries[idx], subs.subspan(0, idx), subs.stp[idx], dv, formatter, ps, skip, max_recursion);
						}
					}
				}
			}
		}

		return StringType("S?"s);
	}
};

const ParseResult* resolve_expression(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp) {
	if (res.comps.size() == 1 and (res.type == expression or res.type == template_arg)) {
		const auto* x = std::get_if<ParseResult>(res.comps.data());
		return resolve_expression(*x, subs, tp);
	}

	if (res.type == template_param) {
		const auto* q = resolve_template_param(res, tp);
		return resolve_expression(*q, subs, tp);
	}

	if (res.type == expr_primary) {
		return &res;
	}

	return nullptr;
}

template <>
struct FormatDemangle<pack_indexing_type> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;

		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				if (not p) {
					p = x;
				} else {
					q = x;
				}
			}
		}
		if (p and q) {
			if (p->type == template_param and dv.resolve_template_args) {
				const auto* pp = resolve_template_param(*p, tp);
				if (pp) {
					p = pp;
					if (p->type == template_arg and p->comps.size() == 1) {
						const auto* pq = std::get_if<ParseResult>(p->comps.data());
						if (pq) {
							p = pq;
						}
					}
				}
			}

			if (p->type == template_arg_pack) {
				const auto* pack_index = resolve_expression(*q, subs, tp);
				if (pack_index and dv.resolve_packs) {
					const ParseResult* p1 = nullptr;
					const ParseResult* p2 = nullptr;
					for (const auto& c : pack_index->comps) {
						if (const auto* x = std::get_if<ParseResult>(&c); x) {
							if (not p1) {
								p1 = x;
							} else {
								p2 = x;
							}
						}
						if (p2 and p2->type == number) {
							if (const auto* x = std::get_if<ParseResult>(p2->comps.data()); x) {
								p2 = x;
							}
						}
						if (p2 and p2->type == nonneg_number) {
							const auto* p2l = std::get_if<std::string_view>(p2->comps.data());
							auto np2l = parse_uint(*p2l);
							if (np2l) {
								auto [pi, pi_len] = *np2l;
								if (p->comps.size() > 1 + pi) {
									const auto* indexed_comp = std::get_if<ParseResult>(&p->comps[pi + 1]);
									if (indexed_comp) {
										return format_demangled_type(*indexed_comp, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
									}
								}
							}
						}
					}
				}

				auto tmp0 = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				if (not tmp0) {
					return tmp0;
				}
				auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return std::unexpected(tmp1.error());
				}
				return formatter.decorate(Decoration::generic_italic, "P") + "<" + compose(*tmp0) + ">" + "...[" + *tmp1 + "]";
			}
			auto tmp0 = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return std::unexpected(tmp1.error());
			}
			return compose(*tmp0) + "...[" + *tmp1 + "]";
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<pack_indexing_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;

		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				if (not p) {
					p = x;
				} else {
					q = x;
				}
			}
		}
		if (p and q) {
			if (p->type == template_param and dv.resolve_template_args) {
				const auto* pp = resolve_template_param(*p, tp);
				if (pp) {
					p = pp;
					if (p->type == template_arg and p->comps.size() == 1) {
						const auto* pq = std::get_if<ParseResult>(p->comps.data());
						if (pq) {
							p = pq;
						}
					}
				}
			}

			if (p->type == template_arg_pack) {
				const auto* pack_index = resolve_expression(*q, subs, tp);
				if (pack_index and dv.resolve_packs) {
					const ParseResult* p1 = nullptr;
					const ParseResult* p2 = nullptr;
					for (const auto& c : pack_index->comps) {
						if (const auto* x = std::get_if<ParseResult>(&c); x) {
							if (not p1) {
								p1 = x;
							} else {
								p2 = x;
							}
						}
						if (p2 and p2->type == number) {
							if (const auto* x = std::get_if<ParseResult>(p2->comps.data()); x) {
								p2 = x;
							}
						}
						if (p2 and p2->type == nonneg_number) {
							const auto* p2l = std::get_if<std::string_view>(p2->comps.data());
							auto np2l = parse_uint(*p2l);
							if (np2l) {
								auto [pi, pi_len] = *np2l;
								if (p->comps.size() > 1 + pi) {
									const auto* indexed_comp = std::get_if<ParseResult>(&p->comps[pi + 1]);
									if (indexed_comp) {
										return format_demangled(*indexed_comp, subs, tp, dv, formatter, ps, skip, max_recursion);
									}
								}
							}
						}
					}
				}

				auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp0) {
					return tmp0;
				}
				auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return tmp1;
				}
				return formatter.decorate(Decoration::generic_italic, "P") + "<" + *tmp0 + ">" + "...[" + *tmp1 + "]";
			}
			auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			return *tmp0 + "...[" + *tmp1 + "]";
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<template_param_decl_llvm> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		const auto* q = std::get_if<std::string_view>(res.comps.data());
		if (*q == "Tn") {
			return {};
		}

		if (*q == "Ty") {
			return StringType(formatter.decorate(Decoration::generic_italic, "typename $T"));
		}
		if (*q == "Tk") {
			for (const auto& c : res.comps) {
				if (const auto* p = std::get_if<ParseResult>(&c); p) {
					return format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				}
			}
		}

		if (*q == "Tp") {
			for (const auto& c : res.comps) {
				if (const auto* p = std::get_if<ParseResult>(&c); p) {
					return format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				}
			}
		}

		if (*q == "TL") {
			const std::string_view* l1 = nullptr;
			const std::string_view* l2 = nullptr;
			for (const auto& c : res.comps) {
				if (const auto* p = std::get_if<ParseResult>(&c); p) {
					if (l1) {
						l2 = std::get_if<std::string_view>(p->comps.data());
					} else {
						l1 = std::get_if<std::string_view>(p->comps.data());
					}
				}
			}

			if (l1 and not l2) {
				auto p1 = parse_uint(*l1);
				if (p1) {
					auto [num1, len1] = *p1;
					if (not dv.resolve_template_args) {
						return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("TL{}_", *l1)));
					}
					auto num2 = 0u;
					if (tp.size() >= num1 + 1) {
						const auto& tl = tp.from_back(num1);
						if (tl.entries.size() > num2) {
							return format_demangled_type(tl.entries[num2], subs, tp, dv, formatter, stack, ps, skip, max_recursion);
						}
					}
				}
			}
			if (l1 and l2) {
				auto p1 = parse_uint(*l1);
				auto p2 = parse_uint(*l2);
				if (p1 and p2) {
					auto [num1, len1] = *p1;
					auto [num2, len2] = *p2;
					if (not dv.resolve_template_args) {
						return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("TL{}_{}", *l1, *l2)));
					}

					if (tp.size() >= num1 + 1) {
						const auto& tl = tp.from_back(num1);
						if (tl.entries.size() > num2) {
							return format_demangled_type(tl.entries[num2], subs, tp, dv, formatter, stack, ps, skip, max_recursion);
						}
					}
				}
			}
			return StringType("TL?"s);
		}

		return StringType(make_error());

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				return format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<template_param> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;

		const auto* pp = std::get_if<ParseResult>(res.comps.data());
		if (pp) {
			if (res.comps.size() == 1) {
				return format_demangled_type(*pp, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
			}
		}
		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (not p) {
			return StringType(make_error());
		}

		if (not tp.empty()) {
			const auto& tpb = tp.back();
			if (not tpb.empty()) {
				if (*p == "T_" or (*p == "T" and res.comps.size() == 2 and std::holds_alternative<std::string_view>(res.comps[1]))) {
					if (not dv.resolve_template_args or (not dv.resolve_packs and std::get_if<ParseResult>(tpb.entries[0].comps.data())->type == template_arg_pack)) {
						return StringType(formatter.decorate(Decoration::generic_italic, "T"));
					}
					return format_demangled_type(tpb.entries[0], subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				}
				if (*p == "T" and res.comps.size() >= 2) {
					const auto* q = std::get_if<ParseResult>(&res.comps[1]);
					if (q and q->type == nonneg_number) {
						const auto* qq = std::get_if<std::string_view>(q->comps.data());
						if (qq) {
							auto num = parse_uint(*qq);
							if (num) {
								auto [val, len] = *num;
								if (val + 1 < tpb.entries.size()) {
									if (not dv.resolve_template_args or (not dv.resolve_packs and std::get_if<ParseResult>(tpb.entries[val + 1].comps.data())->type == template_arg_pack)) {
										return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("T{}", val)));
									}
									return format_demangled_type(tpb.entries[val + 1], subs, tp, dv, formatter, stack, ps, skip, max_recursion);
								}
							}
						}
					}
				}
			}
		}

		// missing template params can happen for lambdas with auto parameters
		if (dv.compiler_dialect == CompilerDialect::clang) {

			// FIXME: this will either resolve to "$T" or "auto" depending on context that we don't track
			//return StringType(formatter.decorate(Decoration::generic_italic, "$T"));
			return StringType(formatter.decorate(Decoration::type_keyword, "auto"));
		}
		if (*p == "T_" or (*p == "T" and res.comps.size() == 2 and std::holds_alternative<std::string_view>(res.comps[1]))) {
			return formatter.decorate(Decoration::type_keyword, "auto") + ":1"s;
		}
		if (*p == "T" and res.comps.size() >= 2) {
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (q and q->type == nonneg_number) {
				const auto* qq = std::get_if<std::string_view>(q->comps.data());
				if (qq) {
					auto num = parse_uint(*qq);
					if (num) {
						auto [val, len] = *num;
						return formatter.decorate(Decoration::type_keyword, "auto") + fmt::format(":{}", val + 1);
					}
				}
			}
		}

		if (dv.compiler_dialect == CompilerDialect::gcc) {
			return StringType(formatter.decorate(Decoration::generic_italic, "$T0"));
		}
		return std::unexpected(ParseError::no_matching_element);
		return StringType("T?"s);
	}

	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (not p) {
			return StringType(make_error());
		}

		if (not tp.empty()) {
			const auto& tpb = tp.back();
			if (not tpb.empty()) {
				if (*p == "T_" or (*p == "T" and res.comps.size() == 2 and std::holds_alternative<std::string_view>(res.comps[1]))) {
					if (not dv.resolve_template_args or (not dv.resolve_packs and std::get_if<ParseResult>(tpb.entries[0].comps.data())->type == template_arg_pack)) {
						return StringType(formatter.decorate(Decoration::generic_italic, "T"));
					}
					return format_demangled(tpb.entries[0], subs, tp, dv, formatter, ps, skip, max_recursion);
				}
				if (*p == "T" and res.comps.size() >= 2) {
					const auto* q = std::get_if<ParseResult>(&res.comps[1]);
					if (q and q->type == nonneg_number) {
						const auto* qq = std::get_if<std::string_view>(q->comps.data());
						if (qq) {
							auto num = parse_uint(*qq);
							if (num) {
								auto [val, len] = *num;
								if (val + 1 < tpb.entries.size()) {
									if (not dv.resolve_template_args or (not dv.resolve_packs and std::get_if<ParseResult>(tpb.entries[val + 1].comps.data())->type == template_arg_pack)) {
										return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("T{}", val)));
									}
									return format_demangled(tpb.entries[val + 1], subs, tp, dv, formatter, ps, skip, max_recursion);
								}
							}
						}
					}
				}
			}
		}

		// missing template params can happen for lambdas with auto parameters
		if (dv.compiler_dialect == CompilerDialect::clang) {
			return StringType(formatter.decorate(Decoration::generic_italic, "$N"));
		}
		if (*p == "T_") {
			return formatter.decorate(Decoration::type_keyword, "auto") + ":1"s;
		}
		if (*p == "T" and res.comps.size() >= 2) {
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (q and q->type == nonneg_number) {
				const auto* qq = std::get_if<std::string_view>(q->comps.data());
				if (qq) {
					auto num = parse_uint(*qq);
					if (num) {
						auto [val, len] = *num;
						return formatter.decorate(Decoration::type_keyword, "auto") + fmt::format(":{}", val + 1);
					}
				}
			}
		}
		if (dv.compiler_dialect == CompilerDialect::gcc) {
			return StringType(formatter.decorate(Decoration::generic_italic, "$N0"));
		}
		return std::unexpected(ParseError::no_matching_element);
		return StringType("T?"s);
	}
};

template <>
struct FormatDemangle<identifier> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)dv;
		(void)subs;
		(void)tp;

		using StringType = typename Formatter::value_type;
		if (const auto* p = std::get_if<std::string_view>(res.comps.data()); p) {
			return StringType(formatter.escape(*p));
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<keyword_cast_operator> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)dv;
		(void)subs;
		(void)tp;

		using StringType = typename Formatter::value_type;
		if (const auto* p = std::get_if<std::string_view>(res.comps.data()); p) {
			const auto& l = *p;
			if (l == "dc") {
				return StringType(formatter.decorate(Decoration::keyword, "dynamic_cast"));
			}
			if (l == "sc") {
				return StringType(formatter.decorate(Decoration::keyword, "static_cast"));
			}
			if (l == "cc") {
				return StringType(formatter.decorate(Decoration::keyword, "const_cast"));
			}
			if (l == "rc") {
				return StringType(formatter.decorate(Decoration::keyword, "reinterpret_cast"));
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<type_expression_operator> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)dv;
		(void)subs;
		(void)tp;

		using StringType = typename Formatter::value_type;
		if (const auto* p = std::get_if<std::string_view>(res.comps.data()); p) {
			const auto& l = *p;
			if (l == "ti") {
				return StringType(formatter.decorate(Decoration::keyword, "typeid"));
			}
			if (l == "st") {
				return StringType(formatter.decorate(Decoration::keyword, "sizeof"));
			}
			if (l == "at") {
				return StringType(formatter.decorate(Decoration::keyword, "alignof"));
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<function_param> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)tp;

		const ParseResult* p = nullptr;
		const std::string_view* q = std::get_if<std::string_view>(res.comps.data());

		if (q and *q == "fL") {
			const auto* level = std::get_if<ParseResult>(&res.comps[1]);
			(void)level;
			for (size_t i = 2; i < res.comps.size(); ++i) {
				if (const auto* x = std::get_if<ParseResult>(&res.comps[i]); x) {
					p = x;
				}
			}

		} else {
			for (const auto& c : res.comps) {
				if (const auto* x = std::get_if<ParseResult>(&c); x) {
					p = x;
				}
			}
		}

		if (dv.compiler_dialect == CompilerDialect::gcc) {
			if (p and p->type == nonneg_number) {
				const auto* pv = std::get_if<std::string_view>(p->comps.data());
				auto num = parse_uint(*pv);
				if (num) {
					auto [val, len] = *num;
					return formatter.decorate(Decoration::generic_italic, "{" + fmt::format("parm#{}", val + 2) + "}");
				}

			} else {
				if (*q == "fpT") {
					return formatter.decorate(Decoration::keyword, "this");
				}
				return formatter.decorate(Decoration::generic_italic, "{parm#1}");
			}
		}

		if (dv.compiler_dialect == CompilerDialect::clang) {
			if (p and p->type == nonneg_number) {
				const auto* pv = std::get_if<std::string_view>(p->comps.data());

				return formatter.decorate(Decoration::generic_italic, fmt::format("fp{}", *pv));

			} else {
				if (*q == "fpT") {
					return formatter.decorate(Decoration::keyword, "this");
				}
				return formatter.decorate(Decoration::generic_italic, "fp");
			}
		}

		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<unresolved_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		/*
  <unresolved-name> ::= [gs] <base-unresolved-name>                     # x or (with "gs") ::x
                    ::= sr <unresolved-type> <base-unresolved-name>     # T::x / decltype(p)::x
                    ::= srN <unresolved-type> <unresolved-qualifier-level>+ E <base-unresolved-name>
                                                                        # T::N::x /decltype(p)::N::x
                    ::= [gs] sr <unresolved-qualifier-level>+ E <base-unresolved-name>  
*/

		std::vector<std::string_view> vl;
		std::vector<const ParseResult*> v;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				v.emplace_back(p);
			}
			if (const auto* q = std::get_if<std::string_view>(&c); q) {
				vl.emplace_back(*q);
			}
		}

		if (vl.size() == 0 and v.size() == 1) {
			return format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
		}

		if (vl.size() == 2 and v.size() >= 3 and vl[0] == "srN") {
			StringType result;
			for (const auto* pc : v) {
				const auto& c = *pc;
				if (not result.empty()) {
					result = result += formatter.decorate(Decoration::noise, "::");
				}
				auto tmp = format_demangled(c, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				result += *tmp;
			}
			return result;
		}

		if (vl.size() == 1 and v.size() >= 2 and vl[0] == "sr") {
			StringType result;
			for (const auto* pc : v) {
				const auto& c = *pc;
				if (not result.empty()) {
					result = result += formatter.decorate(Decoration::noise, "::");
				}
				auto tmp = format_demangled(c, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				result += *tmp;
			}
			return result;
		}
		if (vl.size() == 2 and v.size() >= 2 and vl[0] == "sr") {
			StringType result;
			for (const auto* pc : v) {
				const auto& c = *pc;
				if (not result.empty()) {
					result = result += formatter.decorate(Decoration::noise, "::");
				}
				auto tmp = format_demangled(c, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				result += *tmp;
			}
			return result;
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<expression_operator> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)dv;
		(void)subs;
		(void)tp;

		using StringType = typename Formatter::value_type;
		if (const auto* p = std::get_if<std::string_view>(res.comps.data()); p) {
			const auto& l = *p;
			if (l == "te") {
				return StringType(formatter.decorate(Decoration::keyword, "typeid"));
			}
			if (l == "sz") {
				return StringType(formatter.decorate(Decoration::keyword, "sizeof"));
			}
			if (l == "az") {
				return StringType(formatter.decorate(Decoration::keyword, "alignof"));
			}
			if (l == "nx") {
				return StringType(formatter.decorate(Decoration::keyword, "noexcept"));
			}
			if (l == "tw") {
				return StringType(formatter.decorate(Decoration::keyword, "throw"));
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<keyword_type_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() != 2) {
			return StringType(make_error());
		}

		const auto* p = std::get_if<ParseResult>(res.comps.data());
		const auto* q = std::get_if<ParseResult>(&res.comps[1]);
		if (p and q) {
			auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			return *tmp0 + " (" + *tmp1 + ")";
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<keyword_cast_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() != 3) {
			return StringType(make_error());
		}

		const auto* r = std::get_if<ParseResult>(res.comps.data());
		const auto* p = std::get_if<ParseResult>(&res.comps[1]);
		const auto* q = std::get_if<ParseResult>(&res.comps[2]);
		if (p and q) {
			auto tmp0 = format_demangled(*r, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			auto tmp2 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp2) {
				return tmp2;
			}
			return *tmp0 + formatter.escape("<") + *tmp1 + formatter.escape(">") + "(" + *tmp2 + ")";
		}
		return StringType(make_error());
	}
};
template <>
struct FormatDemangle<keyword_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() != 2) {
			return StringType(make_error());
		}

		const auto* p = std::get_if<ParseResult>(res.comps.data());
		const auto* q = std::get_if<ParseResult>(&res.comps[1]);
		if (p and q) {
			const auto* kw = std::get_if<std::string_view>(p->comps.data());
			if (kw and *kw == "tw") {
				auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp0) {
					return tmp0;
				}
				auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return tmp1;
				}
				auto tmp = *tmp0 + " " + *tmp1;
				if (dv.compiler_dialect == CompilerDialect::clang) {
					return tmp;
				}
				return "(" + tmp + ")";
			}
			auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			if (dv.compiler_dialect == CompilerDialect::gcc) {
				return *tmp0 + " " + *tmp1;
			}
			return *tmp0 + " (" + *tmp1 + ")";
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<rethrow_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)res;
		(void)subs;
		(void)tp;

		using StringType = typename Formatter::value_type;
		if (dv.compiler_dialect == CompilerDialect::clang) {
			return StringType(formatter.decorate(Decoration::keyword, "throw"));
		}

		return "(" + StringType(formatter.decorate(Decoration::keyword, "throw")) + ")";
	}
};

template <>
struct FormatDemangle<number> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (const auto* p = std::get_if<ParseResult>(res.comps.data()); p) {
			if (p->type == nonneg_number) {
				return format_demangledp<nonneg_number>(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
			if (p->type == negative_number) {
				return format_demangledp<negative_number>(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<source_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (p->type == identifier) {
					return format_demangledp<identifier>(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				}
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<unscoped_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() == 2) {
			const auto* p = std::get_if<std::string_view>(res.comps.data());
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (p and q and *p == "St") {
				for (const auto& a : skip.skip) {
					if (not a.demangled_parts.empty() and a.demangled_parts[0] == "std") {
						return format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
					}
				}

				auto tmp = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "std" + formatter.decorate(Decoration::noise, "::") + *tmp;
			}
		}
		if (res.comps.size() == 1) {
			const auto* p = std::get_if<ParseResult>(res.comps.data());
			if (p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				auto man = format_mangled(res);
				auto itags = skip.tags.find(man);
				auto result = formatter.link_to(res, *tmp, subs, tp);
				if (itags != skip.tags.end()) {
					for (auto t : itags->second) {
						formatter.tag(result, t);
					}
				}
				return result;
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

ParseResult extract_typename_from_nested_ctor_or_dtor(const ParseResult& res, const ParseResult* tgt) {
	std::vector<ParseResult> comps;
	for (const auto& c : res.comps) {
		if (const auto* p = std::get_if<ParseResult>(&c); p) {
			if (p->type == ctor_dtor_name and p == tgt) {
				break;
			} else if (p->type == unqualified_name and p->comps.size() == 1 and std::get_if<ParseResult>(p->comps.data()) == tgt) {
				break;
			} else {
				comps.emplace_back(*p);
			}
		}
	}

	if (comps.size() == 1) {
		return comps[0];
	}
	ParseResult result;
	result.type = nested_name;
	result.comps.reserve(comps.size() + 2);
	result.comps.emplace_back("N");
	for (auto& c : comps) {
		result.comps.emplace_back(std::move(c));
	}
	result.comps.emplace_back("E");

	return result;
}

template <>
struct FormatDemangle<nested_name> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		CompositeStack<StringType> result;
		std::optional<ParseResult> cvq;
		std::optional<ParseResult> refq;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		std::vector<const ParseResult*> v;
		std::vector<std::string> skipped;

		for (size_t i = 0; i < res.comps.size(); ++i) {
			const auto& c = res.comps[i];
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				v.emplace_back(p);
			}
		}

		auto nskip = skip;
		if (dv.relative_names) {
			auto tskip = get_relative_names_from_nested_name(res);
			nskip.skip.insert(nskip.skip.end(), tskip.skip.begin(), tskip.skip.end());
		}

		for (size_t i = 0; i < v.size(); ++i) {
			const auto* p = v[i];
			if (p->type == explicit_object_member) {
				continue;
			}
			if (p->type == cv_qualifiers) {
				cvq = *p;
				continue;
			}
			if (p->type == ref_qualifier) {
				refq = *p;
				continue;
			}

			if (p->comps.size() == 1 and p->type == template_prefix) {
				if (const auto* pp = std::get_if<ParseResult>(p->comps.data()); pp) {
					p = pp;
				}
			}
			bool was_ctor_dtor = false;
			if (p->type == unqualified_name and (p->comps.size() == 1 or (p->comps.size() == 2 and std::get_if<ParseResult>(&p->comps[1])->type == abi_tags))) {
				if (const auto* pp = std::get_if<ParseResult>(p->comps.data()); pp and pp->type == ctor_dtor_name) {
					const auto* o = v[i - 1];

					if (const auto* oo = std::get_if<ParseResult>(o->comps.data()); oo and oo->type == template_prefix) {
						if (const auto* ooo = std::get_if<ParseResult>(oo->comps.data()); ooo) {
							o = ooo;
						}
					}
					if (const auto* l = std::get_if<std::string_view>(pp->comps.data()); l) {
						if ((*l)[0] == 'C') {
							if (not result.empty() and p->type != template_args) {
								result += formatter.decorate(Decoration::noise, "::");
							}

							if (l->starts_with("CI") and dv.compiler_dialect == CompilerDialect::gcc) {
								const auto* lt = std::get_if<ParseResult>(&pp->comps[1]);
								auto tmp = format_demangled_short(*lt, subs, tp, dv, formatter, ps, skip, max_recursion);
								if (not tmp) {
									return std::unexpected(tmp.error());
								}
								result += formatter.decorate(Decoration::generic_bold, *tmp);
							} else {
								auto tmp1 = format_demangled_short(*o, subs, tp, dv, formatter, ps, skip, max_recursion);
								if (not tmp1) {
									return std::unexpected(tmp1.error());
								}

								auto tmp2 = formatter.decorate(Decoration::generic_bold, *tmp1);
								if (not skip.tags.empty()) {
									auto tn = extract_typename_from_nested_ctor_or_dtor(res, pp);
									auto bare_res = restore_substitutions_and_template_params(tn, subs, tp);

									auto man = format_mangled(bare_res);
									auto itags = skip.tags.find(man);

									if (itags != skip.tags.end()) {
										for (auto t : itags->second) {
											formatter.tag(tmp2, t);
										}
									}
								}
								result += tmp2;
							}

							was_ctor_dtor = true;
						} else if ((*l)[0] == 'D') {
							if (not result.empty() and p->type != template_args) {
								result += formatter.decorate(Decoration::noise, "::");
							}
							auto tmp1 = format_demangled_short(*o, subs, tp, dv, formatter, ps, skip, max_recursion);
							if (not tmp1) {
								return std::unexpected(tmp1.error());
							}
							auto tmp2 = formatter.decorate(Decoration::generic_bold, *tmp1);
							if (not skip.tags.empty()) {
								auto tn = extract_typename_from_nested_ctor_or_dtor(res, pp);
								auto bare_res = restore_substitutions_and_template_params(tn, subs, tp);

								auto man = format_mangled(bare_res);
								auto itags = skip.tags.find(man);

								if (itags != skip.tags.end()) {
									for (auto t : itags->second) {
										formatter.tag(tmp2, t);
									}
								}
							}

							result += formatter.decorate(Decoration::generic_bold, "~") + tmp2;
							was_ctor_dtor = true;
						}
					}
					if (p->comps.size() == 2) {
						const auto* tags = std::get_if<ParseResult>(&p->comps[1]);
						auto tmp1 = format_demangled(*tags, subs, tp, dv, formatter, ps, skip, max_recursion);
						if (not tmp1) {
							return std::unexpected(tmp1.error());
						}
						result += *tmp1;
					}
				}
			}
			if (not was_ctor_dtor) {
				std::expected<StringType, ParseError> ctmp;
				if (((p->type == prefix or p->type == ProductionType::unqualified_name) and p->comps.size() == 2) or p->type == template_args) {
					ctmp = format_demangled(*p, subs, tp, dv, formatter, ps, nskip, max_recursion);
				} else {
					ctmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				}

				if (not ctmp) {
					return ctmp;
				}
				auto& tmp = *ctmp;

				if (tmp.empty()) {
					continue;
				}
				std::expected<std::string, ParseError> ctmpa;
				if constexpr (std::is_same_v<Formatter, AsciiFormatter>) {
					ctmpa = ctmp;
				} else {
					AsciiFormatter asc;
					ctmpa = format_demangled(*p, subs, tp, dv, asc, ps, skip, max_recursion);
				}
				auto& tmpa = *ctmpa;

				bool skip_this = false;
				for (const auto& alt : skip.skip) {
					bool this_alt = true;
					if (alt.demangled_parts.size() > skipped.size()) {
						for (size_t si = 0; si < skipped.size(); si++) {
							if (alt.demangled_parts[si] != skipped[si]) {
								this_alt = false;
								break;
							}
						}
						if (this_alt and alt.demangled_parts[skipped.size()] == tmpa) {
							skipped.emplace_back(alt.demangled_parts[skipped.size()]);
							skip_this = true;
							break;
						}
					}
				}
				if (skip_this) {
					continue;
				}

				if (dv.separating_whitespace and result.head.ends_with('<') and tmp.starts_with('<')) {
					result += ' ';
				}
				if (tmpa == "_GLOBAL__N_1") {
					if (not result.empty() and p->type != template_args) {
						result += formatter.decorate(Decoration::noise, "::");
					}
					result += formatter.decorate(Decoration::generic_italic, "(anonymous namespace)"s);
				} else {
					if ((p->type != prefix and p->type != template_args and i + 1 == v.size())
					    or (p->type != prefix and p->type != template_args and i + 2 == v.size() and v[i + 1]->type == template_args)) {
						if (not result.empty() and p->type != template_args) {
							result += formatter.decorate(Decoration::noise, "::");
						}
						if ((i + 1 == v.size() and p->type != template_args)
						    or ((i + 2 == v.size()) and v.back()->type == template_args)) {
							tmp = formatter.link_to(res, tmp, subs, tp);

							if (not skip.tags.empty()) {
								auto bare_res = restore_substitutions_and_template_params(res, subs, tp);
								auto man = format_mangled(bare_res);
								auto itags = skip.tags.find(man);

								if (itags != skip.tags.end()) {
									for (auto t : itags->second) {
										formatter.tag(tmp, t);
									}
								}
							}
						}

						result += formatter.decorate(Decoration::generic_bold, tmp);
					} else {
						if (not result.empty() and p->type != template_args) {
							result += formatter.decorate(Decoration::noise, "::");
						}
						if ((i + 1 == v.size() and p->type != template_args)
						    or ((i + 2 == v.size()) and v.back()->type == template_args)) {
							tmp = formatter.link_to(res, tmp, subs, tp);

							if (not skip.tags.empty()) {
								auto bare_res = restore_substitutions_and_template_params(res, subs, tp);
								auto man = format_mangled(bare_res);
								auto itags = skip.tags.find(man);

								if (itags != skip.tags.end()) {
									for (auto t : itags->second) {
										formatter.tag(tmp, t);
									}
								}
							}
						}
						result += tmp;
					}
				}
			}
		}
		if (cvq) {
			const auto* c = std::get_if<std::string_view>(cvq->comps.data());
			if (c and *c == "K") {
				result.tail += formatter.decorate(Decoration::const_keyword, "const");
			}
			if (c and *c == "V") {
				result.tail += formatter.decorate(Decoration::const_keyword, "volatile");
			}
			if (c and *c == "KV") {
				result.tail += formatter.decorate(Decoration::const_keyword, "const");
				result.tail += ' ';
				result.tail += formatter.decorate(Decoration::const_keyword, "volatile");
			}
		}
		if (refq) {
			const auto* c = std::get_if<std::string_view>(refq->comps.data());
			if (c and *c == "R") {
				if (not result.tail.empty()) {
					result.tail += ' ';
				}
				result.tail += formatter.decorate(Decoration::reference, formatter.escape("&"));
			}
			if (c and *c == "O") {
				if (not result.tail.empty()) {
					result.tail += ' ';
				}
				result.tail += formatter.decorate(Decoration::rvalue_reference, formatter.escape("&&"));
			}
		}
		return result;
	}
};

template <>
struct FormatDemangle<partial_nested_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		typename Formatter::value_type result;
		std::vector<std::string> skipped;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				std::expected<std::string, ParseError> tmpa;
				if constexpr (std::is_same_v<Formatter, AsciiFormatter>) {
					tmpa = tmp;
				} else {
					AsciiFormatter asc;
					tmpa = format_demangled(*p, subs, tp, dv, asc, ps, skip, max_recursion);
				}
				if (not tmp) {
					return tmp;
				}
				if (tmp->empty()) {
					continue;
				}

				bool skip_this = false;
				for (const auto& alt : skip.skip) {
					bool this_alt = true;
					if (alt.demangled_parts.size() > skipped.size()) {
						for (size_t si = 0; si < skipped.size(); si++) {
							if (alt.demangled_parts[si] != skipped[si]) {
								this_alt = false;
								break;
							}
						}
						if (this_alt and alt.demangled_parts[skipped.size()] == *tmpa) {
							skipped.emplace_back(alt.demangled_parts[skipped.size()]);
							skip_this = true;
							break;
						}
					}
				}
				if (skip_this) {
					continue;
				}

				if (not result.empty() and p->type != template_args) {
					result += formatter.decorate(Decoration::noise, "::");
				}

				if (*tmpa == "_GLOBAL__N_1") {
					result += formatter.decorate(Decoration::generic_italic, "(anonymous namespace)");
				} else {
					result += *tmp;
				}
			}
		}

		return result;
	}
};

template <typename Formatter>
std::expected<typename Formatter::value_type, ParseError> print_template_args(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, unsigned remaining_template_args, RecursionLimit max_recursion) {
	if (max_recursion == 0) {
		return std::unexpected(ParseError::recursion_reached);
	}
	--max_recursion;
	using StringType = typename Formatter::value_type;

	StringType params;
	size_t pcount = 0;

	for (const auto& c : res.comps) {
		if (const auto* p = std::get_if<ParseResult>(&c); p) {
			if (p->type == requires_clause) {
				auto ntt = tp;
				auto nt = collect_tp(res);
				ntt.add(std::move(nt));
				auto ctmp = format_demangled(*p, subs, ntt, dv, formatter, ps, skip, max_recursion);
				if (not ctmp) {
					return ctmp;
				}
				if (not ctmp->empty()) {
					params += ' ';
				}

				auto& tmp = *ctmp;
				params += tmp;
				continue;
			}

			std::expected<typename Formatter::value_type, ParseError> ctmp;
			bool was_pack = false;
			unsigned pack_size = 0;
			if (p->type == template_arg) {
				if (const auto* x = std::get_if<ParseResult>(p->comps.data()); x) {
					if (x->type == template_arg_pack) {
						ctmp = print_template_args(*x, subs, tp, dv, formatter, ps, skip, remaining_template_args - pcount, max_recursion);
						auto ops = get_pack_size(*x, subs, tp, max_recursion);
						if (ops) {
							pack_size = *ops;
						}
						was_pack = true;
					}
				}
			}
			if (not was_pack) {
				ctmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
			if (not ctmp) {
				return ctmp;
			}
			auto& tmp = *ctmp;
			if (tmp.empty()) {
				continue;
			}
			if (not params.empty()) {
				params += ", "sv;
			}

			if (pcount >= dv.max_template_parameters) {
				params += ".";
				break;
			}

			if (pcount & 1) {
				params += formatter.decorate(Decoration::template_parameter_odd, tmp);
			} else {
				params += formatter.decorate(Decoration::template_parameter_even, tmp);
			}

			if (was_pack) {
				pcount += pack_size;
			} else {
				pcount++;
			}
		}
	}

	return params;
}

template <>
struct FormatDemangle<template_args> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		unsigned remaining_template_args = dv.max_template_parameters;

		using StringType = typename Formatter::value_type;
		StringType result;
		result += formatter.decorate(Decoration::template_brackets, formatter.escape("<"));
		if (dv.max_template_parameters > 0 and dv.nested_template_parameter_reduction > 0) {
			auto adv = dv;
			if (dv.nested_template_parameter_reduction >= dv.max_template_parameters) {
				adv.max_template_parameters = 0;
			} else {
				adv.max_template_parameters = dv.max_template_parameters - dv.nested_template_parameter_reduction;
			}
			auto tmp = print_template_args(res, subs, tp, adv, formatter, ps, skip, remaining_template_args, max_recursion);
			if (not tmp) {
				return tmp;
			}
			result += *tmp;

		} else {
			auto tmp = print_template_args(res, subs, tp, dv, formatter, ps, skip, remaining_template_args, max_recursion);
			if (not tmp) {
				return tmp;
			}
			result += *tmp;
		}

		if (result.ends_with('>') and dv.separating_whitespace) {
			result += ' ';
		}
		result += formatter.decorate(Decoration::template_brackets, formatter.escape(">"));
		return result;
	}
};

template <>
struct FormatDemangle<template_arg_pack> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		typename Formatter::value_type result;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		int pcount = 0;
		PackSelector pa {PackSelector::all};
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (ps.val == PackSelector::all or pcount == ps.val) {
					auto ctmp = format_demangled(*p, subs, tp, dv, formatter, pa, skip, max_recursion);
					if (not ctmp) {
						return ctmp;
					}
					auto& tmp = *ctmp;
					if (tmp.empty()) {
						continue;
					}
					if (not result.empty()) {
						result += ", ";
					}

					if (pcount & 1) {
						result += formatter.decorate(Decoration::template_parameter_odd, tmp);
					} else {
						result += formatter.decorate(Decoration::template_parameter_even, tmp);
					}
				}
				pcount++;
			}
		}

		return result;
	}

	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		typename Formatter::value_type result;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		int pcount = 0;
		PackSelector pa {PackSelector::all};
		auto cstack = stack;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (ps.val == PackSelector::all or pcount == ps.val) {
					auto pstack = cstack;
					auto ctmp = format_demangled_type(*p, subs, tp, dv, formatter, pstack, pa, skip, max_recursion);
					if (not ctmp) {
						return ctmp;
					}
					auto tmp = compose(*ctmp);
					if (tmp.empty()) {
						continue;
					}
					if (not result.empty()) {
						result += ", ";
					}

					if (pcount & 1) {
						result += formatter.decorate(Decoration::template_parameter_odd, tmp);
					} else {
						result += formatter.decorate(Decoration::template_parameter_even, tmp);
					}
					for (size_t j = 0; j < stack.stack.size(); ++j) {
						stack.stack[j].invalidated |= pstack.stack[j].invalidated;
					}
				}
				pcount++;
			}
		}

		return result;
	}
};

template <>
struct FormatDemangle<abi_tags> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		StringType result;
		if (dv.hide_abi_suffix) {
			return {};
		}
		result += "[abi:";
		StringType tags;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto ctmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not ctmp) {
					return ctmp;
				}
				auto& tmp = *ctmp;
				if (tmp.empty()) {
					continue;
				}
				if (not tags.empty()) {
					tags += ", ";
				}

				tags += tmp;
			}
		}
		result += tags;
		result += ']';

		return formatter.decorate(Decoration::noise, result);
	}
};

template <>
struct FormatDemangle<vtable> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "vtable " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};
template <>
struct FormatDemangle<global_sub_for_mangled_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "global initialization " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<construction_vtable> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		const ParseResult* p = nullptr;
		const ParseResult* pn = nullptr;
		const ParseResult* q = nullptr;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				if (not p) {
					p = x;
				} else if (not pn) {
					pn = x;
				} else {
					q = x;
					break;
				}
			}
		}

		if (p and q) {
			auto tmp0 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			return "construction vtable " + formatter.decorate(Decoration::noise, "for") + " " + *tmp0 + formatter.decorate(Decoration::generic_italic, "-in-") + *tmp1;
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<typeinfo> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "typeinfo " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<vtt> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "VTT " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<template_parameter_object> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "template parameter object " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<nonvirtual_thunk> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		bool is_first = true;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (is_first) {
					is_first = false;
					continue;
				}
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "non-virtual thunk " + formatter.decorate(Decoration::noise, "to") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<virtual_thunk> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		bool is_first = true;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (is_first) {
					is_first = false;
					continue;
				}
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "virtual thunk " + formatter.decorate(Decoration::noise, "to") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<virtual_covariant_thunk> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		bool is_first = true;
		bool is_second = true;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (is_first) {
					is_first = false;
					continue;
				}
				if (is_second) {
					is_second = false;
					continue;
				}
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "covariant return thunk " + formatter.decorate(Decoration::noise, "to") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<guard_variable> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "guard variable " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<typeinfo_name_object> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "typeinfo name " + formatter.decorate(Decoration::noise, "for") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<unary_operator_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)dv;
		(void)tp;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<std::string_view>(&c); p) {
				const auto& l = *p;
				for (size_t i = 0; i < size_t(ItaniumOperatorType::number_of_options); ++i) {
					auto op = static_cast<ItaniumOperatorType>(i);
					if (l == to_mangled_name(op)) {
						return formatter.decorate(Decoration::keyword, "operator") + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op));
					}
				}
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<binary_operator_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)subs;
		(void)dv;
		(void)tp;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<std::string_view>(&c); p) {
				const auto& l = *p;
				for (size_t i = 0; i < size_t(ItaniumOperatorType::number_of_options); ++i) {
					auto op = static_cast<ItaniumOperatorType>(i);
					if (l == to_mangled_name(op)) {
						return formatter.decorate(Decoration::keyword, "operator") + formatter.decorate(Decoration::operator_symbol, formatter.escape(to_demangled_operator_name(op)));
					}
				}
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<bare_function_type> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		StringType result;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		result += formatter.decorate(Decoration::call_parentheses, "(");

		unsigned previous_params = 0;
		auto params = format_function_parameters(res.comps, subs, tp, dv, formatter, ps, skip, previous_params, false, max_recursion);

		if (not params) {
			return params;
		}
		result += *params;

		result += formatter.decorate(Decoration::call_parentheses, ")");

		return result;
	}
};

template <>
struct FormatDemangle<lambda_sig> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		StringType result;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		unsigned pskip = 0;
		for (size_t i = 0; i < res.comps.size(); i++) {
			const auto* x = std::get_if<ParseResult>(&res.comps[i]);
			if (x and x->type == template_param_decl_llvm) {
				pskip++;
			} else {
				break;
			}
		}

		auto ntt = tp;
		size_t tn_count = 0;
		size_t ty_count = 0;
		if (pskip > 0) {
			TemplateParams tpb;
			result += formatter.decorate(Decoration::template_brackets, "<");
			for (size_t i = 0; i < pskip; i++) {
				if (i) {
					result += ", ";
				}
				const auto* x = std::get_if<ParseResult>(&res.comps[i]);
				tpb.entries.emplace_back(*x);
				Stacked<StringType> stack;

				if (x->type == template_param_decl_llvm and x->comps.size() == 2 and std::get_if<std::string_view>(x->comps.data()) and *std::get_if<std::string_view>(x->comps.data()) == "Tn") {
					const auto* y = std::get_if<ParseResult>(x->comps.data() + 1);
					auto tmp = compose(format_demangled_type(*y, subs, tp, dv, formatter, stack, ps, skip, max_recursion));
					if (not tmp) {
						return tmp;
					}
					result += *tmp + " " + formatter.decorate(Decoration::generic_italic, "$N");
					if (dv.compiler_dialect == CompilerDialect::clang) {
						if (tn_count > 0) {
							result += fmt::format("{}", tn_count - 1);
						}
					} else {
						result += fmt::format("{}", tn_count);
					}

					tn_count++;
					if (dv.compiler_dialect == CompilerDialect::gcc) {
						ty_count++;
					}

				} else if (x->type == template_param_decl_llvm and x->comps.size() == 1 and std::get_if<std::string_view>(x->comps.data()) and *std::get_if<std::string_view>(x->comps.data()) == "Ty") {
					result += formatter.decorate(Decoration::keyword, "typename") + " " + formatter.decorate(Decoration::generic_italic, "$T");
					if (dv.compiler_dialect == CompilerDialect::clang) {
						if (ty_count > 0) {
							result += fmt::format("{}", ty_count - 1);
						}
					} else {
						result += fmt::format("{}", ty_count);
					}

					ty_count++;
					if (dv.compiler_dialect == CompilerDialect::gcc) {
						tn_count++;
					}

				} else {
					auto tmp = compose(format_demangled_type(*x, subs, tp, dv, formatter, stack, ps, skip, max_recursion));
					if (not tmp) {
						return tmp;
					}
					result += *tmp;
				}
			}
			result += formatter.decorate(Decoration::template_brackets, ">");
			ntt.add(std::move(tpb));
		}

		result += formatter.decorate(Decoration::call_parentheses, "(");
		unsigned previous_params = 0;

		auto comps = std::span<const std::variant<std::string_view, ParseResult>>(res.comps);
		auto params = format_function_parameters(comps.subspan(pskip), subs, ntt, dv, formatter, ps, skip, previous_params, false, max_recursion);
		if (not params) {
			return params;
		}
		result += *params;
		result += formatter.decorate(Decoration::call_parentheses, ")");

		return result;
	}
};

template <>
struct FormatDemangle<operator_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (not p) {
			const auto* q = std::get_if<ParseResult>(res.comps.data());
			return format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
		}
		using StringType = typename Formatter::value_type;

		if (*p == "nw") {
			return formatter.decorate(Decoration::keyword, "operator") + " " + formatter.decorate(Decoration::keyword, "new");
		}
		if (*p == "na") {
			return formatter.decorate(Decoration::keyword, "operator") + " " + formatter.decorate(Decoration::keyword, "new") + formatter.decorate(Decoration::array_brackets, "[]");
		}
		if (*p == "dl") {
			return formatter.decorate(Decoration::keyword, "operator") + " " + formatter.decorate(Decoration::keyword, "delete");
		}
		if (*p == "da") {
			return formatter.decorate(Decoration::keyword, "operator") + " " + formatter.decorate(Decoration::keyword, "delete") + formatter.decorate(Decoration::array_brackets, "[]");
		}
		if (*p == "cl") {
			return formatter.decorate(Decoration::keyword, "operator") + formatter.decorate(Decoration::call_parentheses, "()");
		}
		if (*p == "ix") {
			return formatter.decorate(Decoration::keyword, "operator") + formatter.decorate(Decoration::array_brackets, "[]");
		}
		if (*p == "aw") {
			return formatter.decorate(Decoration::keyword, "operator") + " " + formatter.decorate(Decoration::keyword, "co_await");
		}
		if (*p == "li") {
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			auto tmp = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp) {
				return tmp;
			}
			return formatter.decorate(Decoration::keyword, "operator") + formatter.decorate(Decoration::operator_symbol, "\"\"") + " " + *tmp;
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<vendor_specific_suffix> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		const auto* l = std::get_if<std::string_view>(res.comps.data());
		(void)subs;
		(void)tp;

		if (dv.hide_vendor_suffix) {
			return {};
		}

		using StringType = typename Formatter::value_type;
		if (dv.compiler_dialect == CompilerDialect::gcc) {
			std::vector<std::string_view> parts;
			split(parts, *l, '.');
			auto is_digit = [](char c) { return '0' <= c and c <= '9'; };

			StringType result;
			for (size_t i = 0; i < parts.size(); i++) {
				if (not result.empty()) {
					result += ' ';
				}

				if (i + 1 < parts.size() and is_digit(parts[i + 1][0])) {
					result += fmt::format("[clone .{}.{}]", parts[i], parts[i + 1]);
					i++;
				} else {
					result += fmt::format("[clone .{}]", parts[i]);
				}
			}

			return formatter.decorate(Decoration::noise, result);
		} else {
			return formatter.decorate(Decoration::noise, fmt::format("(.{})", *l));
		}
	}
};
template <>
struct FormatDemangle<exception_spec> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		const auto* l = std::get_if<std::string_view>(res.comps.data());
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (*l == "Do") {
			return formatter.decorate(Decoration::keyword, "noexcept");
		}
		if (*l == "DO") {
			const auto* x = std::get_if<ParseResult>(&res.comps[1]);
			if (x) {
				auto tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return formatter.decorate(Decoration::keyword, "noexcept") + "(" + *tmp + ")";
			}
		}

		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};
template <>
struct FormatDemangle<unnamed_type_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() >= 2) {
			const auto* x = std::get_if<std::string_view>(res.comps.data());
			const auto* y = std::get_if<ParseResult>(&res.comps[1]);
			if (x and y and *x == "Ut" and y->type == nonneg_number) {
				const auto* z = std::get_if<std::string_view>(y->comps.data());
				if (z) {
					if (dv.compiler_dialect == CompilerDialect::clang) {
						return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("'unnamed{}'", *z)));
					}
					auto num = parse_uint(*z);
					if (num) {
						auto [val, len] = *num;

						return StringType(formatter.decorate(Decoration::generic_italic, fmt::format("{}unnamed type#{}{}", '{', val + 2, '}')));
					}
				}
			}
		}

		if (res.comps.size() == 1) {
			const auto* x = std::get_if<std::string_view>(res.comps.data());
			const auto* y = std::get_if<ParseResult>(res.comps.data());
			if (x and *x == "Ut_") {
				if (dv.compiler_dialect == CompilerDialect::clang) {
					return StringType(formatter.decorate(Decoration::generic_italic, "'unnamed'"));
				}
				return StringType(formatter.decorate(Decoration::generic_italic, "{unnamed type#1}"));
			}
			if (y) {
				return format_demangled(*y, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<float_> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)dv;
		(void)subs;
		(void)tp;
		using StringType = typename Formatter::value_type;
		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (not p) {
			return StringType(make_error());
		}
		return formatter.decorate(Decoration::number, *p);
	}
};

template <>
struct FormatDemangle<nonneg_number> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector, const SkipSpec&, RecursionLimit) {
		(void)dv;
		(void)subs;
		(void)tp;

		const auto* p = std::get_if<std::string_view>(res.comps.data());
		if (not p) {
			using StringType = typename Formatter::value_type;
			return StringType(make_error());
		}
		return formatter.decorate(Decoration::number, *p);
	}
};

template <>
struct FormatDemangle<name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() == 2) {
			const auto* p = std::get_if<ParseResult>(res.comps.data());
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (p and q) {
				auto na = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not na) {
					return na;
				}
				auto ta = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not ta) {
					return ta;
				}
				return *na + *ta;
			}
		}

		if (res.comps.size() == 1) {
			const auto* p = std::get_if<ParseResult>(res.comps.data());
			if (p) {
				return format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}

	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (res.comps.size() == 2) {
			const auto* p = std::get_if<ParseResult>(res.comps.data());
			const auto* q = std::get_if<ParseResult>(&res.comps[1]);
			if (p and q) {
				auto na = format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
				auto ta = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not na) {
					return na;
				}
				if (not ta) {
					return ta;
				}
				*na += *ta;
				return na;
			}
		}

		if (res.comps.size() == 1) {
			const auto* p = std::get_if<ParseResult>(res.comps.data());
			if (p) {
				return format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<negative_number> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			if (const auto* x = std::get_if<ParseResult>(&c); x) {
				auto tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return "-" + *tmp;
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <typename F, typename Formatter>
typename Formatter::value_type format_hexfloat(F v, const DemanglingDialect& dv, Formatter& formatter) {
	if (std::isinf(v)) {
		typename Formatter::value_type tmp;
		if (dv.nan_style == NaNStyle::mixed_caps and dv.infinity_style == InfinityStyle::infinity) {
			tmp = formatter.decorate(Decoration::generic_italic, "Infinity");
		}
		if (dv.nan_style == NaNStyle::small_caps and dv.infinity_style == InfinityStyle::infinity) {
			tmp = formatter.decorate(Decoration::generic_italic, "infinity");
		}
		if (dv.nan_style == NaNStyle::all_caps and dv.infinity_style == InfinityStyle::infinity) {
			tmp = formatter.decorate(Decoration::generic_italic, "INFINITY");
		}
		if (dv.nan_style == NaNStyle::mixed_caps and dv.infinity_style == InfinityStyle::inf) {
			tmp = formatter.decorate(Decoration::generic_italic, "Inf");
		}
		if (dv.nan_style == NaNStyle::small_caps and dv.infinity_style == InfinityStyle::inf) {
			tmp = formatter.decorate(Decoration::generic_italic, "inf");
		}
		if (dv.nan_style == NaNStyle::all_caps and dv.infinity_style == InfinityStyle::inf) {
			tmp = formatter.decorate(Decoration::generic_italic, "INF");
		}
		if (dv.infinity_style == InfinityStyle::unicode) {
			tmp = formatter.decorate(Decoration::generic_italic, "∞");
		}
		if (v < F(0)) {
			return "-" + tmp;
		}
		return tmp;
	}
	if (std::isnan(v)) {
		if (dv.nan_style == NaNStyle::mixed_caps) {
			return formatter.decorate(Decoration::generic_italic, "NaN");
		}
		if (dv.nan_style == NaNStyle::all_caps) {
			return formatter.decorate(Decoration::generic_italic, "NAN");
		}
		if (dv.nan_style == NaNStyle::small_caps) {
			return formatter.decorate(Decoration::generic_italic, "nan");
		}
	}
	using StringType = typename Formatter::value_type;
	return StringType(fmt::format("{:a}", v));
}

template <>
struct FormatDemangle<expr_primary> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not p) {
					p = x;
				} else if (not q) {
					q = x;
					break;
				}
			}
		}

		if (not p or not q) {
			if (p) {
				const auto* l = std::get_if<std::string_view>(res.comps.data());
				if (l and *l == "L_Z") {
					return format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				}
			}
			return StringType(make_error());
		}

		const auto* pp = std::get_if<ParseResult>(p->comps.data());

		if (pp and pp->type == builtin_type and q->type == number) {
			const auto* ppp = std::get_if<ParseResult>(pp->comps.data());

			const std::string_view* pl = nullptr;
			const ParseResult* qr = nullptr;
			const std::string_view* qrl = nullptr;
			for (const auto& cc : ppp->comps) {
				const auto* x = std::get_if<std::string_view>(&cc);
				if (x) {
					pl = x;
					break;
				}
			}
			for (const auto& cc : q->comps) {
				const auto* x = std::get_if<ParseResult>(&cc);
				if (x) {
					qr = x;
					break;
				}
			}
			if (not pl or not qr) {
				return StringType(make_error());
			}

			if (*pl == "b" and qr->type == nonneg_number) {
				for (const auto& cc : qr->comps) {
					const auto* x = std::get_if<std::string_view>(&cc);
					if (x) {
						qrl = x;
						break;
					}
				}
				if (not qrl) {
					return StringType(make_error());
				}
				if (*qrl == "0") {
					return StringType("false"sv);
				}
				if (*qrl == "1") {
					return StringType("true"sv);
				}
				return StringType(make_error());
			}

			if (*pl == "i") {
				return format_demangledp<number>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
			if (*pl == "j") {
				auto tmp = format_demangledp<number>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}

				if (dv.literal_decoration == LiteralDecoration::caps) {
					*tmp += "U";
				} else if (dv.literal_decoration == LiteralDecoration::noncaps) {
					*tmp += "u";
				}

				return tmp;
			}
			if (*pl == "l") {
				auto tmp = format_demangledp<number>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}

				if (dv.literal_decoration == LiteralDecoration::caps) {
					*tmp += "L";
				} else if (dv.literal_decoration == LiteralDecoration::noncaps) {
					*tmp += "l";
				}

				return tmp;
			}
			if (*pl == "m") {
				auto tmp = format_demangledp<number>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}

				if (dv.literal_decoration == LiteralDecoration::caps) {
					*tmp += "UL";
				} else if (dv.literal_decoration == LiteralDecoration::noncaps) {
					*tmp += "ul";
				}

				return tmp;
			}
			if (*pl == "x") {
				auto tmp = format_demangledp<number>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}

				if (dv.literal_decoration == LiteralDecoration::caps) {
					*tmp += "LL";
				} else if (dv.literal_decoration == LiteralDecoration::noncaps) {
					*tmp += "ll";
				}

				return tmp;
			}
			if (*pl == "y") {
				auto tmp = format_demangledp<number>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}

				if (dv.literal_decoration == LiteralDecoration::caps) {
					*tmp += "ULL";
				} else if (dv.literal_decoration == LiteralDecoration::noncaps) {
					*tmp += "ull";
				}

				return tmp;
			}
		}

		if (pp and pp->type == builtin_type and q->type == float_) {
			const auto* ppp = std::get_if<ParseResult>(pp->comps.data());

			const std::string_view* pl = nullptr;

			for (const auto& cc : ppp->comps) {
				const auto* x = std::get_if<std::string_view>(&cc);
				if (x) {
					pl = x;
					break;
				}
			}

			if (dv.float_template_constant_style == FloatTemplateConstantStyle::raw_byte_style) {
				if (*pl == "f" or *pl == "d" or *pl == "e" or *pl == "g" or *pl == "DF16b") {
					auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp0) {
						return tmp0;
					}
					auto tmp1 = format_demangledp<float_>(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp1) {
						return tmp1;
					}

					return "(" + *tmp0 + ")" + formatter.decorate(Decoration::generic_italic, "[" + *tmp1 + "]");
				}
			}

			if (dv.float_template_constant_style == FloatTemplateConstantStyle::hexfloat_style) {
#if !defined(__EMSCRIPTEN__)
				if (*pl == "DF16_") {
					const auto* qv = std::get_if<std::string_view>(q->comps.data());
					_Float16 v = 0;
					if (qv and qv->size() == 2 * sizeof(v)) {
						auto iv = parse_uint_base16(*qv);
						if (iv) {
							auto [val, len] = *iv;
							uint16_t uv = val;
							memcpy(&v, &uv, sizeof(v));
							auto fv = float(v);
							return format_hexfloat(fv, dv, formatter) + "f16";
						}
					}
				}
#endif

#if !defined(__EMSCRIPTEN__)
				if (*pl == "DF16b") {
					const auto* qv = std::get_if<std::string_view>(q->comps.data());
					__bf16 v = 0;
					if (qv and qv->size() == 2 * sizeof(v)) {
						auto iv = parse_uint_base16(*qv);
						if (iv) {
							auto [val, len] = *iv;
							uint16_t uv = val;
							memcpy(&v, &uv, sizeof(v));
							auto fv = float(v);
							return format_hexfloat(fv, dv, formatter) + "f";
						}
					}
				}
#endif

				if (*pl == "f" or *pl == "DF32_") {
					const auto* qv = std::get_if<std::string_view>(q->comps.data());
					float v = 0;
					if (qv and qv->size() == 2 * sizeof(v)) {
						auto iv = parse_uint_base16(*qv);
						if (iv) {
							auto [val, len] = *iv;
							uint32_t uv = val;
							memcpy(&v, &uv, sizeof(v));
							return format_hexfloat(v, dv, formatter) + "f";
						}
					}
				}
				if (*pl == "d" or *pl == "DF64_") {
					const auto* qv = std::get_if<std::string_view>(q->comps.data());
					double v = 0;
					if (qv and qv->size() == 2 * sizeof(v)) {
						auto iv = parse_uint_base16(*qv);
						if (iv) {
							auto [val, len] = *iv;
							uint64_t uv = val;
							memcpy(&v, &uv, sizeof(v));
							return format_hexfloat(v, dv, formatter);
						}
					}
				}
			}
		}

		if (const auto* lz = std::get_if<std::string_view>(res.comps.data()); lz and *lz == "L_Z") {
		}

		Stacked<StringType> pstack;
		StringType result;
		result += "(";
		auto tmp0 = compose(format_demangled_type(*p, subs, tp, dv, formatter, pstack, ps, skip, max_recursion));
		if (not tmp0) {
			return tmp0;
		}
		result += *tmp0;
		result += ")";
		auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not tmp1) {
			return tmp1;
		}
		result += *tmp1;
		return result;
	}

	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		(void)stack;
		return expand(form(res, subs, tp, dv, formatter, ps, skip, max_recursion));
	}
};

template <>
struct FormatDemangle<encoding> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		auto fc = classify_encoding(res, subs);
		using StringType = typename Formatter::value_type;
		if (not fc) {
			return StringType(make_error());
		}

		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;
		const ParseResult* w = nullptr;
		const ParseResult* r = nullptr;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not p) {
					p = x;
				} else if (x->type == vendor_ext_arg_type_llvm) {
					w = x;
				} else if (not q and x->type == bare_function_type) {
					q = x;

				} else if (q) {
					r = x;
					break;
				}
			}
		}

		auto nt = collect_tp(*p);
		auto ntt = tp;
		if (not nt.empty()) {
			ntt.add(std::move(nt));
		}

		auto nskip = skip;
		if (dv.relative_names) {
			auto tskip = get_relative_names(res);
			nskip.skip.insert(nskip.skip.end(), tskip.skip.begin(), tskip.skip.end());
		}

		CompositeStack<StringType> result;
		bool explicit_object_param = false;
		StringType ret;
		if (fc->rs == ReturnSignature::mangled_return_type and dv.return_type_style != ReturnTypeStyle::no_return) {
			for (const auto& cq : q->comps) {
				const auto* x = std::get_if<ParseResult>(&cq);
				if (x) {
					Stacked<StringType> pstack;
					auto tmp = compose(format_demangled_type(*x, subs, ntt, dv, formatter, pstack, ps, dv.return_type_style == ReturnTypeStyle::leading_return ? skip : nskip, max_recursion));
					if (not tmp) {
						return tmp;
					}
					ret += *tmp;

					break;
				}
			}
		}

		if (p->type == name) {
			std::string nominal_name;
			if (formatter.can_link()) {
				auto full_name = format_mangled(res);
				nominal_name = format_mangled(*p);
				formatter.add_replacement(nominal_name, full_name);
			}

			const auto* pq = std::get_if<ParseResult>(p->comps.data());
			if (not pq) {
				return StringType(make_error());
			}
			if (pq->type == nested_name) {
				const auto* e = std::get_if<ParseResult>(&pq->comps[1]);
				if (e and e->type == explicit_object_member) {
					explicit_object_param = true;
				}
				auto tmp = format_demangledp<nested_name>(*pq, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return std::unexpected(tmp.error());
				}
				result = *tmp;
			} else if (pq->type == local_name) {
				auto tmp = format_demangledp<local_name>(*pq, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return std::unexpected(tmp.error());
				}
				result = *tmp;
			} else {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				result = std::move(*tmp);
			}
			if (formatter.can_link()) {
				formatter.drop_replacement(nominal_name);
			}

		} else {
			return StringType(make_error());
		}
		result.head = formatter.decorate(Decoration::function_name, result.head);

		if (fc->rs == ReturnSignature::mangled_return_type) {
			if (dv.return_type_style == ReturnTypeStyle::leading_return) {
				result.head = ret + " " + result.head;
			} else if (dv.return_type_style == ReturnTypeStyle::trailing_return_leading_auto) {
				result.head = formatter.decorate(Decoration::type_keyword, "auto") + " " + result.head;
			}
		}

		result += formatter.decorate(Decoration::call_parentheses, "(");
		unsigned previous_params = 0;
		bool had_return = fc->rs != ReturnSignature::mangled_return_type;
		auto params = format_function_parameters(*q, subs, ntt, dv, formatter, ps, nskip, had_return, previous_params, explicit_object_param, max_recursion);
		if (not params) {
			return params;
		}
		result += *params;
		result += formatter.decorate(Decoration::call_parentheses, ")");
		if (not result.tail.empty()) {
			result.head += ' ';
			result.head += std::move(result.tail);
		}

		if (fc->rs == ReturnSignature::mangled_return_type) {
			if (dv.return_type_style == ReturnTypeStyle::trailing_return or dv.return_type_style == ReturnTypeStyle::trailing_return_leading_auto) {
				result.head += " -> ";
				result.head += ret;
			}
		}

		auto& fin = result.head;
		if (w) {
			auto tmp = format_demangled(*w, subs, ntt, dv, formatter, ps, skip, max_recursion);
			if (not tmp) {
				return tmp;
			}
			if (not tmp->empty()) {
				fin += ' ';
			}
			fin += *tmp;
		}
		if (r) {
			auto tdv = dv;
			if (dv.compiler_dialect == CompilerDialect::clang) {
				tdv.resolve_template_args = false;
			}
			auto tmp = format_demangled(*r, subs, ntt, tdv, formatter, ps, skip, max_recursion);
			if (not tmp) {
				return tmp;
			}
			if (not tmp->empty()) {
				fin += ' ';
			}
			fin += *tmp;
		}
		return fin;
	}
};

template <>
struct FormatDemangle<overload_set> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				if (formatter.can_link()) {
					auto full_name = format_mangled(res);
					auto nominal_name = format_mangled(*p);
					formatter.add_replacement(nominal_name, full_name);
				}

				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return formatter.decorate(Decoration::function_name, *tmp);
			}
		}

		return std::unexpected(ParseError::mismatched_literal);
	}
};

template <>
struct FormatDemangle<local_name> {
	template <typename Formatter>
	static std::expected<CompositeStack<typename Formatter::value_type>, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;
		using StringType = typename Formatter::value_type;
		(void)tp;
		NestedTemplateParams fresh_tp;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not p) {
					p = x;
				} else {
					q = x;
					break;
				}
			}
		}
		if (p and q and p->type == encoding and q->type == name) {
			auto ddv = dv;
			if (dv.compiler_dialect == CompilerDialect::gcc) {
				ddv.return_type_style = ReturnTypeStyle::no_return;
			}

			auto ctmp = format_demangled(*p, subs, fresh_tp, ddv, formatter, ps, skip, max_recursion);
			if (not ctmp) {
				return std::unexpected(ctmp.error());
			}
			auto tmp = *ctmp + formatter.decorate(Decoration::noise, "::");
			CompositeStack<StringType> result;

			const auto* qq = std::get_if<ParseResult>(q->comps.data());
			if (qq and qq->type == nested_name) {
				auto nn = format_demangledp<nested_name>(*qq, subs, fresh_tp, ddv, formatter, ps, skip, max_recursion);
				if (not nn) {
					return nn;
				}
				result = *nn;
			} else {
				auto tmp1 = format_demangled(*q, subs, fresh_tp, ddv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return std::unexpected(tmp1.error());
				}
				result = std::move(*tmp1);
			}

			result.head = tmp + result.head;
			return result;
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<closure_type_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		const ParseResult* q = nullptr;
		const ParseResult* r = nullptr;
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not q) {
					q = x;
				} else {
					r = x;
					break;
				}
			}
		}

		if (not q) {
			return std::unexpected(ParseError::input_too_short);
		}

		StringType ret;
		if (dv.compiler_dialect == CompilerDialect::clang) {
			ret += '\'';
		} else {
			ret += '{';
		}
		ret += "lambda"s;
		if (dv.compiler_dialect == CompilerDialect::clang) {
			if (r) {
				const auto* p = std::get_if<std::string_view>(r->comps.data());
				if (p) {
					ret += *p;
				}
			}

			ret += '\'';
		}

		auto pparams = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not pparams) {
			return pparams;
		}

		ret += *pparams;
		if (dv.compiler_dialect == CompilerDialect::gcc) {
			ret += '#';
			if (not r) {
				ret += '1';
			} else {
				const auto* p = std::get_if<std::string_view>(r->comps.data());
				if (not p) {
					return StringType(make_error());
				}
				auto v = parse_uint(*p);
				if (v) {
					ret += fmt::format("{}", v->first + 2);
				}
			}
		}
		if (dv.compiler_dialect == CompilerDialect::gcc) {
			ret += '}';
		}
		ret = formatter.decorate(Decoration::generic_italic, ret);
		return ret;
	}
};

template <>
struct FormatDemangle<requirement> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		using StringType = typename Formatter::value_type;
		--max_recursion;
		if (res.comps.size() == 2) {
			const auto* l = std::get_if<std::string_view>(res.comps.data());
			const auto* p = std::get_if<ParseResult>(&res.comps[1]);
			if (l and p and *l == "X") {
				return format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
		}
		if (res.comps.size() == 4) {
			const auto* l = std::get_if<std::string_view>(res.comps.data());
			const auto* p = std::get_if<ParseResult>(&res.comps[1]);
			const auto* l2 = std::get_if<std::string_view>(&res.comps[2]);
			const auto* q = std::get_if<ParseResult>(&res.comps[3]);
			if (l and l2 and p and q and *l == "X" and *l2 == "R") {
				auto tmp1 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return tmp1;
				}
				Stacked<StringType> stack;
				auto tmp2 = compose(format_demangled_type(*q, subs, tp, dv, formatter, stack, ps, skip, max_recursion));
				if (not tmp2) {
					return tmp2;
				}
				if (dv.compiler_dialect == CompilerDialect::clang) {
					return "{" + *tmp1 + "}" + " -> " + *tmp2;
				}
				return *tmp1 + " -> " + *tmp2;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<requires_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		using StringType = typename Formatter::value_type;
		--max_recursion;
		const auto* l = std::get_if<std::string_view>(res.comps.data());
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (x->type == requirement) {
					v.emplace_back(x);
				} else {
					return StringType(make_error());
				}
			}
		}
		if (l and v.size() == 1) {
			auto tmp = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp) {
				return tmp;
			}
			return formatter.decorate(Decoration::keyword, "requires") + " { " + *tmp + "; }";
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<initializer> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		using StringType = typename Formatter::value_type;
		--max_recursion;
		StringType result;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not result.empty()) {
					result += ", ";
				}
				auto tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				result += *tmp;
			}
		}

		return result;
	}
};

template <>
struct FormatDemangle<conversion_operator_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		for (const auto& c : res.comps) {
			const auto* p = std::get_if<ParseResult>(&c);
			if (p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return formatter.decorate(Decoration::keyword, "operator") + " " + *tmp;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<requires_clause> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		if (dv.hide_requirements) {
			return {};
		}
		for (const auto& c : res.comps) {
			const auto* p = std::get_if<ParseResult>(&c);
			if (p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				return formatter.decorate(Decoration::keyword, "requires") + " " + *tmp;
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<constrained_friend> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			const auto* p = std::get_if<ParseResult>(&c);
			if (p) {
				auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				if (dv.hide_abi_suffix) {
					return tmp;
				}
				if (dv.compiler_dialect == CompilerDialect::clang) {
					return formatter.decorate(Decoration::keyword, "friend") + " " + *tmp;
				}
				return *tmp + formatter.decorate(Decoration::noise, "[friend]");
			}
		}
		using StringType = typename Formatter::value_type;
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		std::vector<std::string_view> vl;
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		if (res.comps.size() == 1) {
			for (const auto& c : res.comps) {
				if (const auto* p = std::get_if<ParseResult>(&c); p) {
					if (p->type == expr_primary or dv.display_expressions) {
						return format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
					}
				}
			}
		}

		if (not dv.display_expressions) {
			return formatter.decorate(Decoration::generic_italic, "X");
		}

		bool has_pi = false;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				v.emplace_back(x);
				if (x->type == initializer) {
					has_pi = true;
				}
			}
		}

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<std::string_view>(&c);
			if (x) {
				vl.emplace_back(*x);
			} else {
				break;
			}
		}

		if (v.size() == 2 and v[0]->type == unary_operator_name and v[0]->comps.size() == 1) {
			const auto* x = std::get_if<std::string_view>(v[0]->comps.data());
			if (not x) {
				return StringType(make_error());
			}
			for (size_t i = 0; i < unsigned(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				const auto& l = *x;
				if (to_mangled_name(op) == l) {
					StringType result;
					if (op != ItaniumOperatorType::pp and op != ItaniumOperatorType::mm) {
						result += formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op));
					}

					const auto* x1 = std::get_if<ParseResult>(v[1]->comps.data());

					auto tmp = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					if ((x1 and x1->type == binary_operator_name and dv.parenthesize_expressions) or (dv.parenthesize_expressions and dv.compiler_dialect == CompilerDialect::gcc)) {
						result += "(" + *tmp + ")";
					} else {
						result += *tmp;
					}
					if (op == ItaniumOperatorType::pp or op == ItaniumOperatorType::mm) {
						result += formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op));
					}

					return result;
				}
			}
		}

		if (v.size() == 4 and v[0]->type == ternary_operator_name and v[0]->comps.size() == 1) {
			const auto* x = std::get_if<std::string_view>(v[0]->comps.data());
			if (not x) {
				return StringType(make_error());
			}

			StringType result;

			auto tmp0 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			result += *tmp0;

			if (dv.compiler_dialect == CompilerDialect::clang) {
				result += ' ';
			}
			result += formatter.decorate(Decoration::operator_symbol, "?");
			if (dv.compiler_dialect == CompilerDialect::clang) {
				result += ' ';
			}
			auto tmp1 = format_demangled(*v[2], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			result += *tmp1;
			result += ' ';
			result += formatter.decorate(Decoration::operator_symbol, ":");
			result += ' ';
			auto tmp2 = format_demangled(*v[3], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp2) {
				return tmp2;
			}
			result += *tmp2;

			return result;
		}

		if (v.size() == 3 and v[0]->type == binary_operator_name and v[0]->comps.size() == 1) {
			const auto* x = std::get_if<std::string_view>(v[0]->comps.data());
			if (not x) {
				return StringType(make_error());
			}
			for (size_t i = 0; i < unsigned(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				const auto& l = *x;
				if (to_mangled_name(op) == l) {
					StringType result;

					const auto* x1 = std::get_if<ParseResult>(v[1]->comps.data());
					auto tmp0 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp0) {
						return tmp0;
					}
					if ((x1 and x1->type == binary_operator_name and dv.parenthesize_expressions) or (dv.parenthesize_expressions and dv.compiler_dialect == CompilerDialect::gcc)) {
						result += '(';
						result += *tmp0;
						result += ')';
					} else {
						result += *tmp0;
					}

					if (dv.whitespace_operator_expressions) {
						result += ' ';
					}
					result += formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op));
					if (dv.whitespace_operator_expressions) {
						result += ' ';
					}
					const auto* x2 = std::get_if<ParseResult>(v[2]->comps.data());
					auto tmp1 = format_demangled(*v[2], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp1) {
						return tmp1;
					}
					if ((x2 and x2->type == binary_operator_name and dv.parenthesize_expressions) or (dv.parenthesize_expressions and dv.compiler_dialect == CompilerDialect::gcc)) {
						result += '(';
						result += *tmp1;
						result += ')';
					} else {
						result += *tmp1;
					}
					return result;
				}
			}
		}

		if (vl.size() == 2) {
			if (v.size() == 2 and vl[0] == "gs" and vl[1] == "nw") {
				StringType result = formatter.decorate(Decoration::noise, "::") + formatter.decorate(Decoration::keyword, "new") + " (";

				auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp0) {
					return tmp0;
				}
				auto tmp1 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return tmp1;
				}
				result += *tmp0;
				result += ") ";
				result += *tmp1;
				return result;
			}

			if (has_pi and v.size() == 3 and vl[0] == "gs" and vl[1] == "nw") {
				StringType result = formatter.decorate(Decoration::noise, "::") + formatter.decorate(Decoration::keyword, "new") + " (";

				auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp0) {
					return tmp0;
				}
				auto tmp1 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return tmp1;
				}
				auto tmp2 = format_demangled(*v[2], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp2) {
					return tmp2;
				}
				result += *tmp0;
				result += ") ";
				result += *tmp1;
				result += '(';
				result += *tmp2;
				result += ')';
				return result;
			}
		}

		if (vl.size() == 1 and vl[0] == "tl" and v.size() >= 1) {
			auto tmp = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp) {
				return tmp;
			}
			auto result = *tmp + "{";
			for (size_t k = 0; k < v.size() - 1; k++) {
				if (k > 0) {
					result += ", ";
				}
				auto t = format_demangled(*v[1 + k], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not t) {
					return t;
				}
				result += *t;
			}

			result += "}";
			return result;
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<prefix_operator_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		std::vector<std::string_view> vl;
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				v.emplace_back(x);
			}
		}

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<std::string_view>(&c);
			if (x) {
				vl.emplace_back(*x);
			} else {
				break;
			}
		}

		if (v.size() == 1) {
			const auto* x = std::get_if<std::string_view>(res.comps.data());
			if (not x) {
				return StringType(make_error());
			}
			for (size_t i = 0; i < unsigned(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				const auto& l = x->substr(0, 2);
				if (to_mangled_name(op) == l) {
					StringType result;
					result += formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op));
					const auto* x1 = std::get_if<ParseResult>(v[1]->comps.data());
					auto tmp = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					if ((x1 and x1->type == binary_operator_name and dv.parenthesize_expressions) or (dv.parenthesize_expressions and dv.compiler_dialect == CompilerDialect::gcc)) {
						result += "(" + *tmp + ")";
					} else {
						result += *tmp;
					}

					return result;
				}
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<fold_left_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> w;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				w.emplace_back(x);
			}
		}
		using namespace std::string_literals;
		auto v = std::span(w).subspan(1);
		const auto* l = std::get_if<std::string_view>(w[0]->comps.data());

		if (v.size() == 1) {
			for (size_t i = 0; i < size_t(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				if (*l == to_mangled_name(op)) {
					auto tmp = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					return "(... " + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op)) + " (" + *tmp + "...))";
				}
			}
		}

		if (v.size() == 2) {
			for (size_t i = 0; i < size_t(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				if (*l == to_mangled_name(op)) {
					auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp0) {
						return tmp0;
					}
					auto tmp1 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp1) {
						return tmp1;
					}
					return "(" + *tmp0 + " " + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op)) + " ... " + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op)) + " (" + *tmp1 + "...))";
				}
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<fold_right_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> w;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				w.emplace_back(x);
			}
		}
		using namespace std::string_literals;
		auto v = std::span(w).subspan(1);
		const auto* l = std::get_if<std::string_view>(w[0]->comps.data());

		if (v.size() == 1) {
			for (size_t i = 0; i < size_t(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				if (*l == to_mangled_name(op)) {
					auto tmp = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					return "((" + *tmp + "...) " + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op)) + " ...)";
				}
			}
		}

		if (v.size() == 2) {
			for (size_t i = 0; i < size_t(ItaniumOperatorType::number_of_options); ++i) {
				auto op = static_cast<ItaniumOperatorType>(i);
				if (*l == to_mangled_name(op)) {
					auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp0) {
						return tmp0;
					}
					auto tmp1 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp1) {
						return tmp1;
					}
					return "((" + *tmp0 + "...) " + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op)) + " ... " + formatter.decorate(Decoration::operator_symbol, to_demangled_operator_name(op)) + " " + *tmp1 + ")";
				}
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<call_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		std::vector<std::string_view> vl;
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				v.emplace_back(x);
			}
		}

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<std::string_view>(&c);
			if (x) {
				vl.emplace_back(*x);
			} else {
				break;
			}
		}
		if (vl.size() == 1 and not v.empty() and vl[0] == "cl") {
			StringType result;
			auto wrapped = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not wrapped) {
				return wrapped;
			}
			if (dv.compiler_dialect == CompilerDialect::gcc and v[0]->type == base_unresolved_name and v[0]->comps.size() == 1 and std::get_if<ParseResult>(v[0]->comps.data())->type == simple_id and std::get_if<ParseResult>(v[0]->comps.data())->comps.size() == 2) {
				result += '(';
			}
			result += *wrapped;
			if (dv.compiler_dialect == CompilerDialect::gcc and v[0]->type == base_unresolved_name and v[0]->comps.size() == 1 and std::get_if<ParseResult>(v[0]->comps.data())->type == simple_id and std::get_if<ParseResult>(v[0]->comps.data())->comps.size() == 2) {
				result += ')';
			}
			result += '(';
			StringType params;
			for (size_t i = 1; i < v.size(); i++) {
				if (not params.empty()) {
					params += ", ";
				}

				auto tmp = format_demangled(*v[i], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp) {
					return tmp;
				}
				params += *tmp;
			}

			result += params;
			result += ')';
			return result;
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<conversion_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		std::vector<const ParseResult*> v;
		std::vector<std::string_view> vl;
		using StringType = typename Formatter::value_type;
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				v.emplace_back(x);
			}
		}

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<std::string_view>(&c);
			if (x) {
				vl.emplace_back(*x);
			} else {
				break;
			}
		}

		if (vl.size() == 1 and v.size() == 2 and vl[0] == "cv" and v[0]->type == ProductionType::type and v[1]->type == expression) {
			auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			StringType tmp = "(" + *tmp0 + ")";

			tmp += formatter.decorate(Decoration::call_parentheses, "(");
			auto tmp1 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			tmp += *tmp1;
			tmp += formatter.decorate(Decoration::call_parentheses, ")");
			return tmp;
		}
		if (not vl.empty() and not v.empty() and vl[0] == "cv" and v[0]->type == ProductionType::type) {
			auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			StringType tmp = "(" + *tmp0 + ")";

			tmp += formatter.decorate(Decoration::call_parentheses, "(");
			StringType params;
			for (size_t i = 1; i < v.size(); i++) {
				if (not params.empty()) {
					params += ", ";
				}
				auto tmp1 = format_demangled(*v[i], subs, tp, dv, formatter, ps, skip, max_recursion);
				if (not tmp1) {
					return tmp1;
				}
				params += *tmp1;
			}
			tmp += params;
			tmp += formatter.decorate(Decoration::call_parentheses, ")");
			return tmp;
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<pack_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;

		using StringType = typename Formatter::value_type;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				auto ops = dv.resolve_packs ? get_pack_size(*p, subs, tp, max_recursion) : std::nullopt;
				if (not ops) {
					auto tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
					if (not tmp) {
						return tmp;
					}
					return *tmp + "...";
				}

				if (*ops == 0) {
					return {};
				}

				StringType result;
				for (int i = 0; i < *ops; ++i) {
					PackSelector pi {i};
					auto ctmp = format_demangled(*p, subs, tp, dv, formatter, pi, skip, max_recursion);
					if (not ctmp) {
						return ctmp;
					}
					auto& tmp = *ctmp;
					if (tmp.empty()) {
						continue;
					}
					if (not result.empty()) {
						result += ", ";
					}
					result += tmp;
				}
				return result;
			}
		}

		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<bind_expression> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		std::vector<const ParseResult*> v;
		std::vector<std::string_view> vl;
		using StringType = typename Formatter::value_type;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				v.emplace_back(x);
			}
		}

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<std::string_view>(&c);
			if (x) {
				vl.emplace_back(*x);
			} else {
				break;
			}
		}

		if (vl.size() == 1 and v.size() == 2) {
			auto tmp0 = format_demangled(*v[0], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp0) {
				return tmp0;
			}
			auto tmp1 = format_demangled(*v[1], subs, tp, dv, formatter, ps, skip, max_recursion);
			if (not tmp1) {
				return tmp1;
			}
			if (vl[0] == "dt") {
				return *tmp0 + "." + *tmp1;
			}
			if (vl[0] == "pt") {
				return *tmp0 + "->" + *tmp1;
			}
			if (vl[0] == "ds") {
				return *tmp0 + ".*" + *tmp1;
			}
		}
		return StringType(make_error());
	}
};

template <>
struct FormatDemangle<unresolved_name_gcc> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;

		if (res.comps.size() < 2) {
			return StringType(make_error());
		}

		const ParseResult* p = nullptr;
		const ParseResult* q = nullptr;

		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				if (not p) {
					p = x;
				} else if (not q) {
					q = x;

					break;
				}
			}
		}

		if (not p or not q) {
			return StringType(make_error());
		}
		auto tmp0 = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not tmp0) {
			return tmp0;
		}
		auto tmp1 = format_demangled(*q, subs, tp, dv, formatter, ps, skip, max_recursion);
		if (not tmp1) {
			return tmp1;
		}
		return *tmp0 + formatter.decorate(Decoration::noise, "::") + *tmp1;
	}
};

template <>
struct FormatDemangle<mangled_name> {
	template <typename Formatter>
	static std::expected<typename Formatter::value_type, ParseError> form(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
		if (max_recursion == 0) {
			return std::unexpected(ParseError::recursion_reached);
		}
		--max_recursion;
		using StringType = typename Formatter::value_type;
		StringType result;
		bool first = true;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				std::expected<StringType, ParseError> tmp;
				if (first) {
					if (formatter.can_link()) {
						auto fullname = format_mangled(res);
						auto nominal_name = format_mangled(*x);
						formatter.add_replacement(nominal_name, fullname);
						tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
						formatter.drop_replacement(nominal_name);
					} else {
						tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
					}

					first = false;
				} else {
					tmp = format_demangled(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
				}
				if (not tmp) {
					return tmp;
				}

				if (tmp->empty()) {
					continue;
				}
				if (not result.empty()) {
					result += ' ';
				}
				result += *tmp;
			}
		}
		return result;
	}
};

template <ProductionType ltype, typename Formatter>
auto format_demangledp(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
	return FormatDemangle<ltype>::form(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

template <ProductionType ltype, typename Formatter>
auto format_demangled_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
	return FormatDemangle<ltype>::form_type(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
}

}

template <typename Formatter>
std::expected<typename Formatter::value_type, ParseError> format_demangled_short(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
	if (max_recursion == 0) {
		return std::unexpected(ParseError::recursion_reached);
	}
	--max_recursion;
	if (res.type == substitution) {
		const auto* p = std::get_if<std::string_view>(res.comps.data());
		using StringType = typename Formatter::value_type;
		if (not p) {
			return StringType(make_error());
		}

		if (*p == "Sa") {
			return StringType("allocator"s);
		}
		if (*p == "Sb") {
			return StringType("basic_string"s);
		}
		if (*p == "Ss") {
			return StringType("basic_string"s);
		}
		if (*p == "Si") {
			return StringType("basic_istream"s);
		}
		if (*p == "So") {
			return StringType("basic_ostream"s);
		}
		if (*p == "Sd") {
			return StringType("basic_iostream"s);
		}
	}
	if (res.type == prefix and res.comps.size() == 1) {
		const auto* p = std::get_if<ParseResult>(res.comps.data());
		if (p) {
			return format_demangled_short(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
		}
	}

	if (res.type == nested_name) {
		std::vector<const ParseResult*> v;
		for (const auto& c : res.comps) {
			const auto* x = std::get_if<ParseResult>(&c);
			if (x) {
				v.emplace_back(x);
			}
		}
		while (not v.empty() and v.back()->type == template_args) {
			v.pop_back();
		}
		return format_demangled(*v.back(), subs, tp, dv, formatter, ps, skip, max_recursion);
	}
	if ((res.type == type or res.type == name or res.type == class_enum_type or res.type == unscoped_template_name) and res.comps.size() == 1) {
		const auto* x = std::get_if<ParseResult>(res.comps.data());
		return format_demangled_short(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
	}

	if ((res.type == name) and res.comps.size() == 2) {
		const auto* x = std::get_if<ParseResult>(res.comps.data());
		return format_demangled_short(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
	}

	if ((res.type == unscoped_name) and res.comps.size() == 2) {
		const auto* x = std::get_if<ParseResult>(&res.comps[1]);
		return format_demangled_short(*x, subs, tp, dv, formatter, ps, skip, max_recursion);
	}

	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

template <typename Formatter>
std::expected<typename Formatter::value_type, ParseError> format_demangled(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
	using StringType = typename Formatter::value_type;
	switch (res.type) {
	case source_name:
		return format_demangledp<source_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case identifier:
		return format_demangledp<identifier>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case nested_name:
		return compose(format_demangledp<nested_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion));
	case local_name:
		return compose(format_demangledp<local_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion));
	case template_args:
		return format_demangledp<template_args>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case substitution:
		return format_demangledp<substitution>(res, subs, tp, dv, formatter, ps, skip, max_recursion);

	case template_param:
		return format_demangledp<template_param>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case operator_name:
		return format_demangledp<operator_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case abi_tags:
		return format_demangledp<abi_tags>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case negative_number:
		return format_demangledp<negative_number>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case nonneg_number:
		return format_demangledp<nonneg_number>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case number:
		return format_demangledp<number>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case expr_primary:
		return format_demangledp<expr_primary>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case encoding:
		return format_demangledp<encoding>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case partial_nested_name:
		return format_demangledp<partial_nested_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case unscoped_name:
		return format_demangledp<unscoped_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case unary_operator_name:
		return format_demangledp<unary_operator_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case binary_operator_name:
		return format_demangledp<binary_operator_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case vtable:
		return format_demangledp<vtable>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case typeinfo:
		return format_demangledp<typeinfo>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case vtt:
		return format_demangledp<vtt>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case typeinfo_name_object:
		return format_demangledp<typeinfo_name_object>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case guard_variable:
		return format_demangledp<guard_variable>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case nonvirtual_thunk:
		return format_demangledp<nonvirtual_thunk>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case virtual_covariant_thunk:
		return format_demangledp<virtual_covariant_thunk>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case virtual_thunk:
		return format_demangledp<virtual_thunk>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case construction_vtable:
		return format_demangledp<construction_vtable>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case global_sub_for_mangled_name:
		return format_demangledp<global_sub_for_mangled_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case closure_type_name:
		return format_demangledp<closure_type_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);

	case unresolved_name_gcc:
		return format_demangledp<unresolved_name_gcc>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case template_arg_pack:
		return format_demangledp<template_arg_pack>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case expression:
		return format_demangledp<expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case requires_clause:
		return format_demangledp<requires_clause>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case requires_expression:
		return format_demangledp<requires_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case conversion_operator_name:
		return format_demangledp<conversion_operator_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case lambda_sig:
		return format_demangledp<lambda_sig>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case vendor_specific_suffix:
		return format_demangledp<vendor_specific_suffix>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case mangled_name:
		return format_demangledp<mangled_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case unnamed_type_name:
		return format_demangledp<unnamed_type_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case keyword_type_expression:
		return format_demangledp<keyword_type_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case keyword_cast_expression:
		return format_demangledp<keyword_cast_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case keyword_expression:
		return format_demangledp<keyword_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case keyword_cast_operator:
		return format_demangledp<keyword_cast_operator>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case type_expression_operator:
		return format_demangledp<type_expression_operator>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case expression_operator:
		return format_demangledp<expression_operator>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case rethrow_expression:
		return format_demangledp<rethrow_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case float_:
		return format_demangledp<float_>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case bare_function_type:
		return format_demangledp<bare_function_type>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case name:
		return format_demangledp<name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case function_param:
		return format_demangledp<function_param>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case unresolved_name:
		return format_demangledp<unresolved_name>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case bind_expression:
		return format_demangledp<bind_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case pack_expression:
		return format_demangledp<pack_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case call_expression:
		return format_demangledp<call_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case conversion_expression:
		return format_demangledp<conversion_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case prefix_operator_expression:
		return format_demangledp<prefix_operator_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case fold_left_expression:
		return format_demangledp<fold_left_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case fold_right_expression:
		return format_demangledp<fold_right_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case pack_indexing_expression:
		return format_demangledp<pack_indexing_expression>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case overload_set:
		return format_demangledp<overload_set>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case exception_spec:
		return format_demangledp<exception_spec>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case vendor_ext_arg_type_llvm:
		return format_demangledp<vendor_ext_arg_type_llvm>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case initializer:
		return format_demangledp<initializer>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case requirement:
		return format_demangledp<requirement>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case constrained_friend:
		return format_demangledp<constrained_friend>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case template_parameter_object:
		return format_demangledp<template_parameter_object>(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	case type:
	case builtin_type:
	case qualified_type: {
		Stacked<StringType> pstack;
		if (const auto* p = std::get_if<ParseResult>(res.comps.data()); p) {
			return compose(format_demangled_type(*p, subs, tp, dv, formatter, pstack, ps, skip, max_recursion));
		}
		return StringType(make_error());
	}

	default:
		break;
	}

	if ((res.comps.size() == 1 and std::get_if<ParseResult>(res.comps.data())) or res.type == simple_id or res.type == prefix or res.type == template_arg or res.type == unqualified_name or res.type == abi_tag or res.type == closure_prefix or res.type == fold_expression or res.type == dot_vendor_specific_suffix or res.type == mangled_name_apple) {
		StringType result;
		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				std::expected<StringType, ParseError> tmp;
				if (p->type == ProductionType::type) {
					Stacked<StringType> pstack;
					tmp = compose(format_demangled_type(*p, subs, tp, dv, formatter, pstack, ps, skip, max_recursion));
				} else {
					tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				}
				if (not tmp) {
					return tmp;
				}

				if (result.empty()) {
					result = std::move(*tmp);
				} else {
					if (result.ends_with('<') and tmp->starts_with('<') and dv.separating_whitespace) {
						result += ' ';
					}
					result += *tmp;
				}
			}
		}

		return result;
	}

	if (res.comps.size() == 2 and res.type == ProductionType::template_param_decl_llvm) {
		const auto* l = std::get_if<std::string_view>(res.comps.data());
		const auto* p = std::get_if<ParseResult>(res.comps.data() + 1);
		if (l and p and *l == "Tn") {
			if (dv.compiler_dialect == CompilerDialect::gcc) {
				return formatter.decorate(Decoration::generic_italic, "$N0");
			}
			return formatter.decorate(Decoration::generic_italic, "$N");
			if (p->type == ProductionType::type) {
				Stacked<StringType> pstack;
				return compose(format_demangled_type(*p, subs, tp, dv, formatter, pstack, ps, skip, max_recursion));
			} else {
				return format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
			}
		}
	}

	return StringType(make_error());
}

template <typename Formatter>
std::expected<CompositeStack<typename Formatter::value_type>, ParseError> format_demangled_type(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, Formatter& formatter, Stacked<typename Formatter::value_type>& stack, PackSelector ps, const SkipSpec& skip, RecursionLimit max_recursion) {
	using StringType = typename Formatter::value_type;
	switch (res.type) {
	case template_param:
		return format_demangled_type<template_param>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case substitution:
		return format_demangled_type<substitution>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case template_arg_pack:
		return format_demangled_type<template_arg_pack>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);

	case reference_type:
		return format_demangled_type<reference_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case rvalue_reference_type:
		return format_demangled_type<rvalue_reference_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case const_type:
		return format_demangled_type<const_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case pointer_type:
		return format_demangled_type<pointer_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case restrict_type:
		return format_demangled_type<restrict_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case pointer_to_member_type:
		return format_demangled_type<pointer_to_member_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case function_type:
		return format_demangled_type<function_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case decltype_:
		return format_demangled_type<decltype_>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case array_type:
		return format_demangled_type<array_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case vector_type:
		return format_demangled_type<vector_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case builtin_boolean_type:
		return format_demangled_type<builtin_boolean_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case builtin_real_type:
		return format_demangled_type<builtin_real_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case builtin_integral_type:
		return format_demangled_type<builtin_integral_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case builtin_other_type:
		return format_demangled_type<builtin_other_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case complex_type_c99:
		return format_demangled_type<complex_type_c99>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case class_enum_type:
		return format_demangled_type<class_enum_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case pack_type:
		return format_demangled_type<pack_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case extended_qualifier:
		return format_demangled_type<extended_qualifier>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case expr_primary:
		return format_demangled_type<expr_primary>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case name:
		return format_demangled_type<name>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case template_param_decl_llvm:
		return format_demangled_type<template_param_decl_llvm>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case pack_indexing_type:
		return format_demangled_type<pack_indexing_type>(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
	case type:
	case builtin_type:
	case qualified_type:
	case template_arg: {
		if (const auto* p = std::get_if<ParseResult>(res.comps.data()); p) {
			return format_demangled_type(*p, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
		}
		return StringType(make_error());
	}
	default:
		break;
	}

	if ((res.comps.size() == 1 and std::get_if<ParseResult>(res.comps.data())) or res.type == simple_id or res.type == prefix) {
		StringType result;

		for (const auto& c : res.comps) {
			if (const auto* p = std::get_if<ParseResult>(&c); p) {
				std::expected<StringType, ParseError> tmp;
				if (p->type == ProductionType::type) {
					Stacked<StringType> pstack;
					tmp = compose(format_demangled_type(*p, subs, tp, dv, formatter, pstack, ps, skip, max_recursion));
				} else {
					tmp = format_demangled(*p, subs, tp, dv, formatter, ps, skip, max_recursion);
				}
				if (not tmp) {
					return std::unexpected(tmp.error());
				}

				if (result.empty()) {
					result = std::move(*tmp);
				} else {
					if (result.ends_with('<') and tmp->starts_with('<') and dv.separating_whitespace) {
						result += ' ';
					}
					result += *tmp;
				}
			}
		}

		return result;
	}
	return StringType(make_error());
}

std::expected<std::string, ParseError> format_demangled_ascii(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	AsciiFormatter formatter;
	PackSelector ps;
	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

std::expected<CompositeStack<std::string>, ParseError> format_demangled_type_ascii(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	AsciiFormatter formatter;
	Stacked<std::string> stack;
	PackSelector ps;
	return format_demangled_type(res, subs, tp, dv, formatter, stack, ps, skip, max_recursion);
}

std::expected<HighlightedText<HighlightLight>, ParseError> format_demangled_light_high(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	HighlightLightFormatter formatter;
	PackSelector ps;
	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

std::expected<HighlightedText<HighlightDark>, ParseError> format_demangled_dark_high(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	HighlightDarkFormatter formatter;
	PackSelector ps;
	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

std::expected<std::string, ParseError> format_demangled_cli_light(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	auto tmp = format_demangled_light_high(res, subs, tp, dv, skip, max_recursion);
	auto result = render_cli(tmp);
	return result;
}

std::expected<std::string, ParseError> format_demangled_cli_dark(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	auto tmp = format_demangled_dark_high(res, subs, tp, dv, skip, max_recursion);
	auto result = render_cli(tmp);
	return result;
}

std::expected<std::string, ParseError> format_demangled_html_light(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	auto tmp = format_demangled_light_high(res, subs, tp, dv, skip, max_recursion);
	auto result = render_html(tmp);
	return result;
}

std::expected<std::string, ParseError> format_demangled_html_dark(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	auto tmp = format_demangled_dark_high(res, subs, tp, dv, skip, max_recursion);
	auto result = render_html(tmp);
	return result;
}

ParseResult restore_substitutions(const ParseResult& r, const SubstitutionTableView& subs) {
	if (r.type == ProductionType::substitution) {
		auto [subbed, new_subs, tp] = resolve_substitution(r, subs);
		if (subbed) {
			return *subbed;
		} else {
			return r;
		}
	}
	ParseResult res;
	res.type = r.type;
	for (const auto& c : r.comps) {
		const auto* p = std::get_if<ParseResult>(&c);
		if (p) {
			res.comps.emplace_back(restore_substitutions(*p, subs));
		} else {
			res.comps.emplace_back(c);
		}
	}

	return res;
}

ParseResult restore_substitutions_and_template_params(const ParseResult& r, const SubstitutionTableView& subs, const NestedTemplateParams& tp) {
	if (r.type == ProductionType::substitution) {
		if (r.comps.size() > 1 or *std::get_if<std::string_view>(r.comps.data()) == "S_") {
			auto [subbed, new_subs, stp] = resolve_substitution(r, subs);
			if (subbed) {
				return *subbed;
				return restore_substitutions_and_template_params(*subbed, subs, *stp);
			} else {
				return r;
			}
		} else {
			return r;
		}
	} else if (r.type == ProductionType::template_param) {
		const auto* subbed = resolve_template_param(r, tp);
		if (subbed) {
			return *subbed;
			return restore_substitutions_and_template_params(*subbed, subs, tp);
		} else {
			return r;
		}
	}
	ParseResult res;
	res.type = r.type;
	for (const auto& c : r.comps) {
		const auto* p = std::get_if<ParseResult>(&c);
		if (p) {
			res.comps.emplace_back(restore_substitutions_and_template_params(*p, subs, tp));
		} else {
			res.comps.emplace_back(c);
		}
	}

	return res;
}

struct ItaniumXmlLinker {
	bool can_link() const {
		return true;
	}
	using value_type = std::string;
	std::string link_target(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp) const {
		auto tmp = restore_substitutions_and_template_params(res, subs, tp);
		auto true_mang = format_mangled(res);
		auto tit = replacement.find(true_mang);
		if (tit != replacement.end()) {
			return fmt::format("/{}/{}", prefix, tit->second);
		}

		auto mang = format_mangled(tmp);

		auto it = replacement.find(mang);
		if (it != replacement.end()) {
			return fmt::format("/{}/{}", prefix, it->second);
		}
		return fmt::format("/{}/{}", prefix, mang);
	}
	std::string link_to(const ParseResult& res, std::string_view tn, const SubstitutionTableView& subs, const NestedTemplateParams& tp) const {
		return hyperlink(link_target(res, subs, tp), tn, cfg.navigation);
	}
	std::map<std::string, std::string> replacement;
	void add_replacement(std::string a, const std::string& b) {
		auto it = replacement.find(b);
		if (it != replacement.end()) {
			replacement.try_emplace(std::move(a), it->second);
		} else {
			replacement.try_emplace(std::move(a), b);
		}
	}
	void drop_replacement(const std::string& a) {
		replacement.erase(a);
	}
	std::string prefix;
	PageConfig cfg;
	bool no_linking = false;
};

template <typename HighlightType>
struct ItaniumHighlightLinker {
	bool can_link() const {
		return true;
	}
	using value_type = HighlightedText<HighlightType>;
	std::string link_target(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp) const {
		auto tmp = restore_substitutions_and_template_params(res, subs, tp);
		auto true_mang = format_mangled(res);
		auto tit = replacement.find(true_mang);
		if (tit != replacement.end()) {
			return fmt::format("/{}/{}", prefix, tit->second);
		}

		auto mang = format_mangled(tmp);

		auto it = replacement.find(mang);
		if (it != replacement.end()) {
			return fmt::format("/{}/{}", prefix, it->second);
		}
		return fmt::format("/{}/{}", prefix, mang);
	}
	HighlightedTextSegment<HighlightType> link_to(const ParseResult& res, HighlightedTextSegment<HighlightType> tn, const SubstitutionTableView& subs, const NestedTemplateParams& tp) const {
		tn.hl.link = link_target(res, subs, tp);
		return tn;
	}
	HighlightedText<HighlightType> link_to(const ParseResult& res, HighlightedText<HighlightType> tn, const SubstitutionTableView& subs, const NestedTemplateParams& tp) const {
		for (auto& ts : tn.sg) {
			ts = link_to(res, ts, subs, tp);
		}
		return tn;
	}
	std::map<std::string, std::string> replacement;
	void add_replacement(std::string a, const std::string& b) {
		auto it = replacement.find(b);
		if (it != replacement.end()) {
			replacement.try_emplace(std::move(a), it->second);
		} else {
			replacement.try_emplace(std::move(a), b);
		}
	}
	void drop_replacement(const std::string& a) {
		replacement.erase(a);
	}
	std::string prefix;
	PageConfig cfg;
	bool no_linking = false;
};
using ItaniumXmlFormatter = Formatter<XmlDecorator, XmlEscaper, ItaniumXmlLinker>;
using HighlightLightLinkFormatter = Formatter<HighlightDecorator<HighlightLight>, AsciiEscaper, ItaniumHighlightLinker<HighlightLight>>;
using HighlightDarkLinkFormatter = Formatter<HighlightDecorator<HighlightDark>, AsciiEscaper, ItaniumHighlightLinker<HighlightDark>>;

std::expected<HighlightedText<HighlightLight>, ParseError> format_demangled_link_light_high(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	HighlightLightLinkFormatter formatter;
	PackSelector ps;
	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

std::expected<HighlightedText<HighlightDark>, ParseError> format_demangled_link_dark_high(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	HighlightDarkLinkFormatter formatter;
	PackSelector ps;
	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

std::expected<std::string, ParseError> format_demangled_link_light_html(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion, std::string_view prefix) {
	HighlightLightLinkFormatter formatter;
	formatter.linker.prefix = prefix;
	PackSelector ps;
	auto tmp = format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	auto result = render_html(tmp, formatter.linker.cfg.navigation);
	return result;
}

std::expected<std::string, ParseError> format_demangled_link_dark_html(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion, std::string_view prefix) {
	HighlightDarkLinkFormatter formatter;
	formatter.linker.prefix = prefix;
	PackSelector ps;
	auto tmp = format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
	auto result = render_html(tmp, formatter.linker.cfg.navigation);
	return result;
}

using LengthOnlyFormatter = Formatter<LengthOnlyDecorator, LengthOnlyEscaper, NopLinker<LengthOnly>>;

std::expected<LengthOnly, ParseError> format_demangled_ascii_length(const ParseResult& res, const SubstitutionTableView& subs, const NestedTemplateParams& tp, const DemanglingDialect& dv, const SkipSpec& skip, RecursionLimit max_recursion) {
	LengthOnlyFormatter formatter;
	PackSelector ps;
	return format_demangled(res, subs, tp, dv, formatter, ps, skip, max_recursion);
}

}
