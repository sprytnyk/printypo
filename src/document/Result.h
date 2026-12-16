#pragma once

#include <QString>
#include <QtGlobal>

#include <optional>
#include <utility>
#include <variant>

namespace pp {

struct Error {
    QString code;
    QString message;

    Error() = default;
    Error(QString c, QString m) : code(std::move(c)), message(std::move(m)) {}
};

inline Error error(QString code, QString message)
{
    return Error{std::move(code), std::move(message)};
}

template <typename T> class Result
{
public:
    Result(T value) : m_value(std::move(value)) {}
    Result(Error err) : m_value(std::move(err)) {}

    bool ok() const { return std::holds_alternative<T>(m_value); }
    explicit operator bool() const { return ok(); }

    const T &value() const
    {
        Q_ASSERT_X(ok(), "Result::value", "called on a failed result");
        return std::get<T>(m_value);
    }
    T &value()
    {
        Q_ASSERT_X(ok(), "Result::value", "called on a failed result");
        return std::get<T>(m_value);
    }
    const T *operator->() const { return &value(); }
    T *operator->() { return &value(); }

    const Error &error() const
    {
        Q_ASSERT_X(!ok(), "Result::error", "called on a successful result");
        return std::get<Error>(m_value);
    }

private:
    std::variant<T, Error> m_value;
};

template <> class Result<void>
{
public:
    Result() = default;
    Result(Error err) : m_error(std::move(err)) {}

    bool ok() const { return !m_error.has_value(); }
    explicit operator bool() const { return ok(); }

    const Error &error() const
    {
        Q_ASSERT_X(!ok(), "Result::error", "called on a successful result");
        return m_error.value();
    }

private:
    std::optional<Error> m_error;
};

}
